package io.github.ankidesk.domain.auth

import kotlinx.coroutines.flow.Flow

interface AuthRepository {
    fun observeSession(): Flow<SessionState>

    suspend fun register(email: String, password: String, locale: String)

    suspend fun verifyEmail(email: String, code: String): AccountUser

    suspend fun login(email: String, password: String): AccountUser

    suspend fun logout()

    suspend fun setServerUrl(serverUrl: String)
}
