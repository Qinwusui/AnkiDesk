package io.github.ankidesk.feature.auth

import io.github.ankidesk.domain.auth.AnkiError

internal data class AuthStrings(
    val title: String,
    val subtitle: String,
    val signInTab: String,
    val signUpTab: String,
    val verifyTitle: String,
    val emailPlaceholder: String,
    val passwordPlaceholder: String,
    val codePlaceholder: String,
    val signInButton: String,
    val signUpButton: String,
    val verifyButton: String,
    val backToSignIn: String,
    val working: String,
    val verificationSentInfo: String,
    val emailNotVerifiedInfo: String,
    val emailAlreadyRegisteredMsg: String,
    val captchaTitle: String,
    val captchaHint: String,
    val captchaLoading: String,
    val captchaRefresh: String,
    val captchaCancel: String,
    val captchaRequiredMsg: String,
    val captchaFailedMsg: String,
    val resendCooldownFmt: (Int) -> String,
    val invalidInputMsg: String,
    val invalidEmailMsg: String,
    val shortPasswordMsg: String,
    val invalidCodeMsg: String,
    val invalidCredentialsMsg: String,
    val rateLimitedMsg: String,
    val networkErrorMsg: String,
    val requestErrorMsg: String,
)

internal fun authStrings(isZh: Boolean): AuthStrings =
    if (isZh) {
        AuthStrings(
            title = "AnkiDesk",
            subtitle = "登录或注册账户以管理你的设备",
            signInTab = "登录",
            signUpTab = "注册",
            verifyTitle = "验证邮箱",
            emailPlaceholder = "邮箱地址",
            passwordPlaceholder = "密码（至少 8 位）",
            codePlaceholder = "6 位验证码",
            signInButton = "登录",
            signUpButton = "发送验证码",
            verifyButton = "验证并登录",
            backToSignIn = "返回登录",
            working = "处理中…",
            verificationSentInfo = "验证码已发送，请查看邮箱。",
            emailNotVerifiedInfo = "邮箱尚未验证，已重新发送 6 位验证码。",
            emailAlreadyRegisteredMsg = "该邮箱已注册，请直接登录。",
            captchaTitle = "完成安全验证",
            captchaHint = "向右拖动滑块完成拼图",
            captchaLoading = "正在加载拼图…",
            captchaRefresh = "换一张",
            captchaCancel = "取消",
            captchaRequiredMsg = "请先完成滑块拼图验证。",
            captchaFailedMsg = "滑块验证未通过，请重试。",
            resendCooldownFmt = { s -> "${s}s 后可重新获取" },
            invalidInputMsg = "请检查输入内容后重试。",
            invalidEmailMsg = "请输入有效的邮箱地址。",
            shortPasswordMsg = "密码至少需要 8 个字符。",
            invalidCodeMsg = "验证码无效或已过期。",
            invalidCredentialsMsg = "邮箱或密码错误。",
            rateLimitedMsg = "尝试过于频繁，请稍后再试。",
            networkErrorMsg = "连接失败，请检查网络后重试。",
            requestErrorMsg = "请求失败，请稍后重试。",
        )
    } else {
        AuthStrings(
            title = "AnkiDesk",
            subtitle = "Sign in or create an account to manage your devices",
            signInTab = "Sign in",
            signUpTab = "Sign up",
            verifyTitle = "Verify email",
            emailPlaceholder = "Email address",
            passwordPlaceholder = "Password (min 8 chars)",
            codePlaceholder = "6-digit code",
            signInButton = "Sign in",
            signUpButton = "Send verification code",
            verifyButton = "Verify & sign in",
            backToSignIn = "Back to sign in",
            working = "Working…",
            verificationSentInfo = "Verification code sent. Check your email.",
            emailNotVerifiedInfo = "Email is not verified yet. A fresh 6-digit code has been sent.",
            emailAlreadyRegisteredMsg = "This email is already registered. Please sign in instead.",
            captchaTitle = "Security verification",
            captchaHint = "Drag the slider to fit the puzzle",
            captchaLoading = "Loading puzzle…",
            captchaRefresh = "Refresh",
            captchaCancel = "Cancel",
            captchaRequiredMsg = "Please complete the slider puzzle first.",
            captchaFailedMsg = "Puzzle verification failed. Please try again.",
            resendCooldownFmt = { s -> "Resend in ${s}s" },
            invalidInputMsg = "Check your input and try again.",
            invalidEmailMsg = "Enter a valid email address.",
            shortPasswordMsg = "Password must be at least 8 characters.",
            invalidCodeMsg = "The verification code is wrong or expired.",
            invalidCredentialsMsg = "Wrong email or password.",
            rateLimitedMsg = "Too many attempts. Please wait and try again.",
            networkErrorMsg = "Could not connect. Check your network and try again.",
            requestErrorMsg = "Request failed. Try again later.",
        )
    }

internal fun mapAuthError(error: AnkiError, strings: AuthStrings): String =
    when (error) {
        is AnkiError.InvalidInput -> strings.invalidInputMsg
        AnkiError.InvalidCredentials -> strings.invalidCredentialsMsg
        is AnkiError.EmailNotVerified -> strings.emailNotVerifiedInfo
        AnkiError.EmailAlreadyRegistered -> strings.emailAlreadyRegisteredMsg
        AnkiError.CaptchaRequired -> strings.captchaRequiredMsg
        AnkiError.CaptchaFailed -> strings.captchaFailedMsg
        AnkiError.InvalidVerificationCode -> strings.invalidCodeMsg
        is AnkiError.RateLimited -> strings.rateLimitedMsg
        is AnkiError.Network -> strings.networkErrorMsg
        is AnkiError.Server -> strings.requestErrorMsg
        AnkiError.SessionExpired, AnkiError.DeviceNotFound -> strings.requestErrorMsg
    }
