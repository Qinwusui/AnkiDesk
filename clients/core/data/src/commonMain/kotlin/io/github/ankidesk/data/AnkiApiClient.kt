package io.github.ankidesk.data

import io.ktor.client.HttpClient
import io.ktor.client.call.body
import io.ktor.client.request.delete
import io.ktor.client.request.get
import io.ktor.client.request.header
import io.ktor.client.request.patch
import io.ktor.client.request.post
import io.ktor.client.request.setBody
import io.ktor.client.statement.HttpResponse
import io.ktor.client.statement.bodyAsText
import io.ktor.http.ContentType
import io.ktor.http.HttpHeaders
import io.ktor.http.HttpStatusCode
import io.ktor.http.contentType
import io.ktor.http.isSuccess
import kotlinx.coroutines.CancellationException
import kotlinx.serialization.json.Json
import io.github.ankidesk.domain.auth.AnkiError
import io.github.ankidesk.domain.auth.AnkiException
import io.github.ankidesk.domain.session.EffectiveProxy

private const val DEFAULT_RETRY_AFTER_SECONDS = 60L
private const val HTTP_TOO_MANY_REQUESTS = 429
private const val MAX_ERROR_BODY_PREVIEW = 120

internal class AnkiApiClient(
    private val httpProvider: () -> HttpClient,
    private val effectiveProxy: () -> EffectiveProxy = { EffectiveProxy() },
    private val onProxyFailure: (String) -> Unit = {},
) {
    constructor(http: HttpClient) : this(httpProvider = { http })

    private val http: HttpClient get() = httpProvider()
    private val json = Json { ignoreUnknownKeys = true }

    suspend fun register(baseUrl: String, email: String, password: String, locale: String, captchaToken: String? = null) {
        executeRequest {
            http.post("${cleanBaseUrl(baseUrl)}/v1/auth/register") {
                contentType(ContentType.Application.Json)
                setBody(CredentialsRequestDto(email = email, password = password, locale = locale, captchaToken = captchaToken))
            }
        }
    }

    suspend fun requestCaptcha(baseUrl: String, purpose: String): CaptchaChallengeResponseDto =
        executeRequestJson {
            http.post("${cleanBaseUrl(baseUrl)}/v1/captcha/challenge") {
                contentType(ContentType.Application.Json)
                setBody(CaptchaChallengeRequestDto(purpose = purpose))
            }
        }

    suspend fun verifyCaptcha(baseUrl: String, req: CaptchaVerifyRequestDto): CaptchaVerifyResponseDto =
        executeRequestJson {
            http.post("${cleanBaseUrl(baseUrl)}/v1/captcha/verify") {
                contentType(ContentType.Application.Json)
                setBody(req)
            }
        }

    suspend fun verifyEmail(baseUrl: String, email: String, code: String): TokenResponseDto =
        executeRequestJson {
            http.post("${cleanBaseUrl(baseUrl)}/v1/auth/verify-email") {
                contentType(ContentType.Application.Json)
                setBody(VerifyEmailRequestDto(email = email, code = code))
            }
        }

    suspend fun login(baseUrl: String, email: String, password: String): TokenResponseDto =
        executeRequestJson(emailForVerifyHint = email) {
            http.post("${cleanBaseUrl(baseUrl)}/v1/auth/login") {
                contentType(ContentType.Application.Json)
                setBody(CredentialsRequestDto(email = email, password = password))
            }
        }

    suspend fun refresh(baseUrl: String, refreshToken: String): TokenResponseDto =
        executeRequestJson {
            http.post("${cleanBaseUrl(baseUrl)}/v1/auth/refresh") {
                contentType(ContentType.Application.Json)
                setBody(RefreshRequestDto(refreshToken = refreshToken))
            }
        }

    suspend fun logout(baseUrl: String, refreshToken: String) {
        executeRequest {
            http.post("${cleanBaseUrl(baseUrl)}/v1/auth/logout") {
                contentType(ContentType.Application.Json)
                setBody(RefreshRequestDto(refreshToken = refreshToken))
            }
        }
    }

    suspend fun listDevices(baseUrl: String, accessToken: String): List<DeviceDto> =
        executeRequestJson<DeviceListResponseDto> {
            http.get("${cleanBaseUrl(baseUrl)}/v1/devices") {
                header(HttpHeaders.Authorization, "Bearer $accessToken")
            }
        }.devices

    suspend fun registerDevice(baseUrl: String, accessToken: String, req: RegisterDeviceRequestDto): DeviceDto =
        executeRequestJson {
            http.post("${cleanBaseUrl(baseUrl)}/v1/devices") {
                header(HttpHeaders.Authorization, "Bearer $accessToken")
                contentType(ContentType.Application.Json)
                setBody(req)
            }
        }

    suspend fun heartbeatDevice(baseUrl: String, accessToken: String, deviceId: String) {
        executeRequest {
            http.post("${cleanBaseUrl(baseUrl)}/v1/devices/$deviceId/heartbeat") {
                header(HttpHeaders.Authorization, "Bearer $accessToken")
            }
        }
    }

    suspend fun offlineDevice(baseUrl: String, accessToken: String, deviceId: String) {
        executeRequest {
            http.post("${cleanBaseUrl(baseUrl)}/v1/devices/$deviceId/offline") {
                header(HttpHeaders.Authorization, "Bearer $accessToken")
            }
        }
    }

    suspend fun revokeDevice(baseUrl: String, accessToken: String, deviceId: String) {
        executeRequest {
            http.delete("${cleanBaseUrl(baseUrl)}/v1/devices/$deviceId") {
                header(HttpHeaders.Authorization, "Bearer $accessToken")
            }
        }
    }

    suspend fun rotateConnectCode(baseUrl: String, accessToken: String, deviceId: String): DeviceDto =
        executeRequestJson {
            http.post("${cleanBaseUrl(baseUrl)}/v1/devices/$deviceId/connect-code/rotate") {
                header(HttpHeaders.Authorization, "Bearer $accessToken")
            }
        }

    suspend fun setAllowCodeConnect(baseUrl: String, accessToken: String, deviceId: String, allow: Boolean): DeviceDto =
        executeRequestJson {
            http.patch("${cleanBaseUrl(baseUrl)}/v1/devices/$deviceId/connect-code") {
                header(HttpHeaders.Authorization, "Bearer $accessToken")
                contentType(ContentType.Application.Json)
                setBody(UpdateConnectCodeRequestDto(allowCodeConnect = allow))
            }
        }

    private suspend inline fun <reified T> executeRequestJson(
        emailForVerifyHint: String = "",
        crossinline call: suspend () -> HttpResponse,
    ): T {
        val response = executeRequest(emailForVerifyHint, call)
        return response.body()
    }

    private suspend inline fun executeRequest(
        emailForVerifyHint: String = "",
        crossinline call: suspend () -> HttpResponse,
    ): HttpResponse {
        val response = executeTransportWithFallback(call)
        if (!response.status.isSuccess()) {
            throw mapHttpError(json, response, emailForVerifyHint)
        }
        return response
    }

    @Suppress("TooGenericExceptionCaught")
    private suspend inline fun executeTransportWithFallback(crossinline call: suspend () -> HttpResponse): HttpResponse {
        val used = effectiveProxy()
        return try {
            val res = call()
            if (used.isManualActive && res.status.value == 407) {
                onProxyFailure("proxy-auth-failed")
                call()
            } else {
                res
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            val reason = classifyProxyException(e, used)
            if (reason != null) {
                onProxyFailure(reason)
                try {
                    call()
                } catch (ce: CancellationException) {
                    throw ce
                } catch (retryErr: Exception) {
                    throw AnkiException(AnkiError.Network(retryErr.message ?: "network error"), cause = retryErr)
                }
            } else {
                throw AnkiException(AnkiError.Network(e.message ?: "network error"), cause = e)
            }
        }
    }
}

private suspend fun mapHttpError(json: Json, response: HttpResponse, emailForVerifyHint: String): AnkiException {
    val rawBody = runCatching { response.bodyAsText() }.getOrDefault("")
    val parsed = runCatching { json.decodeFromString<ErrorEnvelopeDto>(rawBody).error }.getOrNull()
    val retryAfter = response.headers[HttpHeaders.RetryAfter]?.toLongOrNull() ?: DEFAULT_RETRY_AFTER_SECONDS
    val mapped =
        when (parsed?.code) {
            "invalid_input" -> AnkiError.InvalidInput(parsed.field, parsed.message)
            "invalid_credentials" -> AnkiError.InvalidCredentials
            "email_not_verified" -> AnkiError.EmailNotVerified(emailForVerifyHint)
            "email_already_registered" -> AnkiError.EmailAlreadyRegistered
            "captcha_required" -> AnkiError.CaptchaRequired
            "captcha_failed" -> AnkiError.CaptchaFailed
            "invalid_code" -> AnkiError.InvalidVerificationCode
            "rate_limited" -> AnkiError.RateLimited(retryAfter)
            "invalid_token" -> AnkiError.SessionExpired
            "device_not_found" -> AnkiError.DeviceNotFound
            else -> fallbackError(response.status, retryAfter, rawBody)
        }
    return AnkiException(mapped, message = parsed?.message ?: response.status.description)
}

private fun fallbackError(status: HttpStatusCode, retryAfter: Long, rawBody: String): AnkiError =
    when (status.value) {
        HttpStatusCode.Unauthorized.value -> AnkiError.SessionExpired
        HttpStatusCode.NotFound.value -> AnkiError.DeviceNotFound
        HTTP_TOO_MANY_REQUESTS -> AnkiError.RateLimited(retryAfter)
        else -> AnkiError.Server("${status.value}: ${rawBody.take(MAX_ERROR_BODY_PREVIEW)}")
    }

private fun cleanBaseUrl(url: String): String = url.trim().trimEnd('/')
