package io.github.ankidesk.data

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
internal data class CredentialsRequestDto(
    val email: String,
    val password: String,
    val locale: String? = null,
    @SerialName("captcha_token") val captchaToken: String? = null,
)

@Serializable
internal data class CaptchaChallengeRequestDto(val purpose: String)

@Serializable
internal data class CaptchaChallengeResponseDto(
    @SerialName("challenge_id") val challengeId: String,
    val width: Int,
    val height: Int,
    @SerialName("piece_size") val pieceSize: Int,
    val y: Int,
    @SerialName("bg_png") val bgPng: String,
    @SerialName("piece_png") val piecePng: String,
    @SerialName("expires_in") val expiresIn: Int,
)

@Serializable
internal data class CaptchaVerifyRequestDto(
    @SerialName("challenge_id") val challengeId: String,
    val x: Int,
    @SerialName("duration_ms") val durationMs: Long,
    val trail: List<List<Int>>,
)

@Serializable
internal data class CaptchaVerifyResponseDto(
    @SerialName("captcha_token") val captchaToken: String,
    @SerialName("expires_in") val expiresIn: Int,
)

@Serializable
internal data class VerifyEmailRequestDto(val email: String, val code: String)

@Serializable
internal data class RefreshRequestDto(
    @SerialName("refresh_token") val refreshToken: String,
)

@Serializable
internal data class TokenResponseDto(
    @SerialName("access_token") val accessToken: String,
    @SerialName("token_type") val tokenType: String,
    @SerialName("expires_in") val expiresIn: Long,
    @SerialName("refresh_token") val refreshToken: String,
    val user: UserDto,
)

@Serializable
internal data class UserDto(
    val id: String,
    val email: String,
    @SerialName("email_verified") val emailVerified: Boolean,
    val locale: String,
)

@Serializable
internal data class RegisterDeviceRequestDto(
    val name: String,
    val platform: String,
    @SerialName("public_key") val publicKey: String,
)

@Serializable
internal data class DeviceListResponseDto(val devices: List<DeviceDto>)

@Serializable
internal data class UpdateConnectCodeRequestDto(
    @SerialName("allow_code_connect") val allowCodeConnect: Boolean,
)

@Serializable
internal data class DeviceDto(
    val id: String,
    val name: String,
    val platform: String,
    val online: Boolean,
    @SerialName("last_seen_at") val lastSeenAt: String? = null,
    @SerialName("connect_code") val connectCode: String = "",
    @SerialName("allow_code_connect") val allowCodeConnect: Boolean = true,
)

@Serializable
internal data class ErrorEnvelopeDto(val error: ErrorBodyDto)

@Serializable
internal data class ErrorBodyDto(val code: String, val message: String, val field: String? = null)
