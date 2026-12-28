package io.github.ankidesk.data

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import io.github.ankidesk.database.DeviceCache
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.auth.AuthRepository
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.auth.SliderCaptchaAnswer
import io.github.ankidesk.domain.auth.SliderCaptchaChallenge

@Suppress("TooManyFunctions") // Account operations and token/local-invalidation lifecycle share the same state.
class DefaultAuthRepository internal constructor(
    private val api: AnkiApiClient,
    private val store: SessionStore,
    private val deviceCache: DeviceCache,
) : AuthRepository {
    private val mutationMutex = Mutex()
    private val authenticationEpoch = MutableStateFlow(0L)
    val currentAuthenticationEpoch: Long get() = authenticationEpoch.value
    private val sessionFlow = MutableStateFlow(toSessionState(store.loadForStartup()))

    override fun observeSession(): Flow<SessionState> = sessionFlow.asStateFlow()

    internal suspend fun <T> withSessionMutation(action: suspend () -> T): T = mutationMutex.withLock { action() }

    override suspend fun register(email: String, password: String, locale: String, captchaToken: String?) =
        withSessionMutation {
            val persisted = store.load()
            api.register(persisted.serverUrl, email.trim(), password, locale, captchaToken)
            authenticationEpoch.value++
            sessionFlow.value = SessionState.VerificationPending(email = email.trim(), serverUrl = persisted.serverUrl)
        }

    override suspend fun requestSliderCaptcha(purpose: String): SliderCaptchaChallenge {
        val persisted = store.load()
        val resp = api.requestCaptcha(persisted.serverUrl, purpose)
        return SliderCaptchaChallenge(
            challengeId = resp.challengeId,
            width = resp.width,
            height = resp.height,
            pieceSize = resp.pieceSize,
            y = resp.y,
            bgPng = resp.bgPng,
            piecePng = resp.piecePng,
            expiresIn = resp.expiresIn,
        )
    }

    override suspend fun verifySliderCaptcha(answer: SliderCaptchaAnswer): String {
        val persisted = store.load()
        val resp =
            api.verifyCaptcha(
                persisted.serverUrl,
                CaptchaVerifyRequestDto(
                    challengeId = answer.challengeId,
                    x = answer.x,
                    durationMs = answer.durationMs,
                    trail = answer.trail.map { listOf(it.dx, it.dy, it.dtMs) },
                ),
            )
        return resp.captchaToken
    }

    override suspend fun verifyEmail(email: String, code: String): AccountUser =
        withSessionMutation {
            val persisted = store.load()
            val resp = api.verifyEmail(persisted.serverUrl, email.trim(), code.trim())
            applyTokens(persisted, resp, newAuthentication = true)
        }

    override suspend fun login(email: String, password: String): AccountUser =
        withSessionMutation {
            val persisted = store.load()
            val trimmedEmail = email.trim()
            try {
                val resp = api.login(persisted.serverUrl, trimmedEmail, password)
                applyTokens(persisted, resp, newAuthentication = true)
            } catch (e: AnkiException) {
                if (e.error is AnkiError.EmailNotVerified) {
                    authenticationEpoch.value++
                    sessionFlow.value = SessionState.VerificationPending(email = trimmedEmail, serverUrl = persisted.serverUrl)
                }
                throw e
            }
        }

    internal suspend fun invalidateLocalSession(
        expectedEpoch: Long = currentAuthenticationEpoch,
        isConnectionCurrent: () -> Boolean = { true },
    ): Boolean =
        withSessionMutation {
            if (expectedEpoch != currentAuthenticationEpoch) false else clearSession { isConnectionCurrent() }
        }

    override suspend fun logout() =
        withSessionMutation {
            val persisted = store.load()
            val access = persisted.accessToken
            val deviceId = persisted.currentDeviceId
            if (!access.isNullOrBlank() && !deviceId.isNullOrBlank()) {
                runIgnoringApiFailure { api.offlineDevice(persisted.serverUrl, access, deviceId) }
            }
            val refresh = persisted.refreshToken
            if (!refresh.isNullOrBlank()) runIgnoringApiFailure { api.logout(persisted.serverUrl, refresh) }
            clearSession(newAuthentication = true)
            Unit
        }

    override suspend fun setServerUrl(serverUrl: String) =
        withSessionMutation {
            val normalized = normalizeServerUrl(serverUrl)
            val previous = store.load()
            if (previous.serverUrl != normalized) {
                val updated = previous.copy(serverUrl = normalized, serverExplicitlySelected = true)
                store.save(updated)
                authenticationEpoch.value++
                sessionFlow.value = toSessionState(updated, currentAuthenticationEpoch)
            }
        }

    suspend fun <T> withAuthenticated(block: suspend (serverUrl: String, accessToken: String) -> T): T {
        val current = store.load()
        val epoch = currentAuthenticationEpoch
        val access = current.accessToken ?: throw AnkiException(AnkiError.SessionExpired)
        return try {
            block(current.serverUrl, access)
        } catch (e: AnkiException) {
            if (e.error != AnkiError.SessionExpired) throw e
            val refreshedAccess = refreshAccessToken(failedAccessToken = access, expectedEpoch = epoch)
            block(store.load().serverUrl, refreshedAccess)
        }
    }

    suspend fun tokenForSession(failedAccessToken: String? = null): Pair<String, String> {
        val current = store.load()
        val access = current.accessToken
        return if (failedAccessToken == null && !access.isNullOrBlank()) {
            current.serverUrl to access
        } else {
            val refreshed = refreshAccessToken(failedAccessToken.orEmpty())
            store.load().serverUrl to refreshed
        }
    }

    internal suspend fun updateCurrentDeviceId(deviceId: String?, expectedEpoch: Long = currentAuthenticationEpoch) =
        withSessionMutation {
            if (expectedEpoch == currentAuthenticationEpoch) {
                val updated = store.load().copy(currentDeviceId = deviceId)
                store.save(updated)
                sessionFlow.value = toSessionState(updated, currentAuthenticationEpoch)
            }
        }

    private suspend fun refreshAccessToken(failedAccessToken: String, expectedEpoch: Long = currentAuthenticationEpoch): String =
        withSessionMutation {
            if (expectedEpoch != currentAuthenticationEpoch) throw AnkiException(AnkiError.SessionExpired)
            val latest = store.load()
            val latestAccess = latest.accessToken
            if (latestAccess != null && latestAccess != failedAccessToken) {
                return@withSessionMutation latestAccess
            }
            val refresh = latest.refreshToken
            if (refresh.isNullOrBlank()) {
                clearSession()
                throw AnkiException(AnkiError.SessionExpired)
            }
            try {
                val resp = api.refresh(latest.serverUrl, refresh)
                applyTokens(latest, resp)
                resp.accessToken
            } catch (e: AnkiException) {
                if (e.error == AnkiError.SessionExpired) {
                    clearSession()
                }
                throw e
            }
        }

    private fun applyTokens(previous: PersistedSession, resp: TokenResponseDto, newAuthentication: Boolean = false): AccountUser {
        val sameUser = previous.userId == resp.user.id
        val updated =
            previous.copy(
                accessToken = resp.accessToken,
                refreshToken = resp.refreshToken,
                userId = resp.user.id,
                userEmail = resp.user.email,
                userEmailVerified = resp.user.emailVerified,
                userLocale = resp.user.locale,
                currentDeviceId = if (sameUser) previous.currentDeviceId else null,
            )
        store.save(updated)
        if (newAuthentication) authenticationEpoch.value++
        sessionFlow.value = toSessionState(updated, currentAuthenticationEpoch)
        return AccountUser(resp.user.id, resp.user.email, resp.user.emailVerified, resp.user.locale)
    }

    private suspend fun clearSession(newAuthentication: Boolean = false, isCurrent: () -> Boolean = { true }): Boolean {
        val previous = store.load()
        currentCoroutineContext().ensureActive()
        if (!isCurrent()) return false
        withContext(NonCancellable) {
            val cleared =
                previous.copy(
                    accessToken = null,
                    refreshToken = null,
                    userId = null,
                    userEmail = null,
                    userEmailVerified = false,
                    currentDeviceId = null,
                )
            store.save(cleared)
            deviceCache.clear()
            if (newAuthentication) authenticationEpoch.value++
            sessionFlow.value = toSessionState(cleared, currentAuthenticationEpoch)
        }
        return true
    }
}

private suspend inline fun runIgnoringApiFailure(block: () -> Unit) {
    try {
        block()
    } catch (e: CancellationException) {
        throw e
    } catch (_: AnkiException) {
    }
}

private fun normalizeServerUrl(raw: String): String {
    val trimmed = raw.trim().trimEnd('/')
    if (trimmed.isEmpty() || (!trimmed.startsWith("http://") && !trimmed.startsWith("https://"))) {
        throw AnkiException(AnkiError.InvalidInput("server_url", "Server URL must start with http:// or https://"))
    }
    return trimmed
}

private fun toSessionState(s: PersistedSession, authenticationEpoch: Long = 0L): SessionState {
    val uid = s.userId
    val email = s.userEmail
    val hasTokens = !s.accessToken.isNullOrBlank() && !s.refreshToken.isNullOrBlank()
    return if (hasTokens && uid != null && email != null) {
        SessionState.SignedIn(
            user = AccountUser(uid, email, s.userEmailVerified, s.userLocale),
            currentDeviceId = s.currentDeviceId,
            serverUrl = s.serverUrl,
            authenticationEpoch = authenticationEpoch,
        )
    } else {
        SessionState.SignedOut(serverUrl = s.serverUrl)
    }
}
