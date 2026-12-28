package io.github.ankidesk.feature.auth

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.input.rememberTextFieldState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.flow.distinctUntilChanged
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIconButton
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiParticleBackground
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTextField
import io.github.ankidesk.ui.designsystem.AnkiTheme

private val MAX_CARD_WIDTH = 440.dp
private val BRAND_SIZE = 32.dp
private val BRAND_RADIUS = 9.dp

@Composable
fun AuthScreen(
    store: AuthStore,
    isZh: Boolean,
    onToggleLanguage: () -> Unit,
    darkTheme: Boolean,
    onToggleTheme: () -> Unit,
    modifier: Modifier = Modifier,
    proxyActive: Boolean = false,
    proxyDegraded: Boolean = false,
    onOpenProxySettings: (() -> Unit)? = null,
) {
    val state by store.state.collectAsState()
    val strings = authStrings(isZh)

    LaunchedEffect(isZh) {
        store.dispatch(AuthIntent.SetLocale(isZh))
    }

    AnkiParticleBackground(modifier = modifier) {
        Column(
            modifier =
                Modifier
                    .fillMaxSize()
                    .windowInsetsPadding(WindowInsets.safeDrawing)
                    .imePadding()
                    .verticalScroll(rememberScrollState())
                    .padding(20.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(20.dp),
        ) {
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Row(
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Box(
                        Modifier.size(BRAND_SIZE).clip(RoundedCornerShape(BRAND_RADIUS)).background(AnkiTheme.colors.primary),
                        contentAlignment = Alignment.Center,
                    ) {
                        AnkiText("AD", style = AnkiTheme.typography.label, color = AnkiTheme.colors.onPrimary)
                    }
                    AnkiText("AnkiDesk", style = AnkiTheme.typography.title)
                }
                TopPreferencesBar(
                    isZh = isZh,
                    onToggleLanguage = onToggleLanguage,
                    darkTheme = darkTheme,
                    onToggleTheme = onToggleTheme,
                    proxyActive = proxyActive,
                    proxyDegraded = proxyDegraded,
                    onOpenProxySettings = onOpenProxySettings,
                )
            }
            Spacer(Modifier.height(4.dp))
            AnkiCard(modifier = Modifier.widthIn(max = MAX_CARD_WIDTH).fillMaxWidth()) {
                AuthCardBody(state = state, strings = strings, onIntent = store::dispatch)
            }
            if (state.captchaChallenge != null || state.captchaLoading) {
                SliderCaptchaDialog(
                    challenge = state.captchaChallenge,
                    loading = state.captchaLoading,
                    errorMessage = state.captchaError,
                    strings = strings,
                    onSubmit = { x, durationMs, trail -> store.dispatch(AuthIntent.SubmitCaptcha(x, durationMs, trail)) },
                    onRefresh = { store.dispatch(AuthIntent.RefreshCaptcha) },
                    onDismiss = { store.dispatch(AuthIntent.DismissCaptcha) },
                )
            }
            AnkiText(
                if (isZh) "端到端加密 · 跨平台远程控制" else "E2E encrypted remote desktop",
                color = AnkiTheme.colors.textSecondary,
            )
        }
    }
}

@Composable
private fun TopPreferencesBar(
    isZh: Boolean,
    onToggleLanguage: () -> Unit,
    darkTheme: Boolean,
    onToggleTheme: () -> Unit,
    modifier: Modifier = Modifier,
    proxyActive: Boolean = false,
    proxyDegraded: Boolean = false,
    onOpenProxySettings: (() -> Unit)? = null,
) {
    Row(modifier = modifier, horizontalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.space)) {
        if (onOpenProxySettings != null) {
            Box {
                AnkiIconButton(
                    icon = AnkiIconType.Settings,
                    contentDescription = if (isZh) "代理设置" else "Proxy settings",
                    onClick = onOpenProxySettings,
                )
                if (proxyActive || proxyDegraded) {
                    Box(
                        Modifier
                            .align(Alignment.TopEnd)
                            .padding(4.dp)
                            .size(8.dp)
                            .clip(CircleShape)
                            .background(if (proxyDegraded) AnkiTheme.colors.danger else AnkiTheme.colors.primary),
                    )
                }
            }
        }
        AnkiIconButton(
            icon = AnkiIconType.Globe,
            contentDescription = if (isZh) "EN" else "中文",
            onClick = onToggleLanguage,
        )
        AnkiIconButton(
            icon = if (darkTheme) AnkiIconType.Sun else AnkiIconType.Moon,
            contentDescription =
                if (darkTheme) {
                    if (isZh) "浅色" else "Light"
                } else {
                    if (isZh) "深色" else "Dark"
                },
            onClick = onToggleTheme,
        )
    }
}

@Composable
private fun AuthCardBody(state: AuthUiState, strings: AuthStrings, onIntent: (AuthIntent) -> Unit) {
    val emailField = rememberTextFieldState(state.email)
    val passwordField = rememberTextFieldState(state.password)
    val codeField = rememberTextFieldState(state.verificationCode)
    BindAuthFields(emailField, passwordField, codeField, onIntent)

    Column(verticalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.spaceMedium)) {
        AnkiText(strings.title, style = AnkiTheme.typography.title)
        AnkiText(
            text = if (state.mode == AuthMode.VerifyEmail) strings.verifyTitle else strings.subtitle,
            color = AnkiTheme.colors.textSecondary,
        )
        if (state.mode != AuthMode.VerifyEmail) {
            AuthModeTabs(state = state, strings = strings, onIntent = onIntent)
        }
        AnkiTextField(
            state = emailField,
            modifier = Modifier.fillMaxWidth(),
            placeholder = strings.emailPlaceholder,
            enabled = !state.busy,
        )
        if (state.mode == AuthMode.VerifyEmail) {
            AnkiTextField(
                state = codeField,
                modifier = Modifier.fillMaxWidth(),
                placeholder = strings.codePlaceholder,
                enabled = !state.busy,
            )
        } else {
            AnkiTextField(
                state = passwordField,
                modifier = Modifier.fillMaxWidth(),
                placeholder = strings.passwordPlaceholder,
                enabled = !state.busy,
                isPassword = true,
            )
        }
        state.infoMessage?.let { msg -> AnkiText(msg, color = AnkiTheme.colors.primary) }
        state.errorMessage?.let { msg -> AnkiText(msg, color = AnkiTheme.colors.danger) }
        AuthSubmitSection(state = state, strings = strings, onIntent = onIntent)
    }
}

@Composable
private fun BindAuthFields(
    emailField: androidx.compose.foundation.text.input.TextFieldState,
    passwordField: androidx.compose.foundation.text.input.TextFieldState,
    codeField: androidx.compose.foundation.text.input.TextFieldState,
    onIntent: (AuthIntent) -> Unit,
) {
    LaunchedEffect(emailField) {
        snapshotFlow { emailField.text.toString() }.distinctUntilChanged().collect { onIntent(AuthIntent.UpdateEmail(it)) }
    }
    LaunchedEffect(passwordField) {
        snapshotFlow { passwordField.text.toString() }.distinctUntilChanged().collect { onIntent(AuthIntent.UpdatePassword(it)) }
    }
    LaunchedEffect(codeField) {
        snapshotFlow { codeField.text.toString() }.distinctUntilChanged().collect { onIntent(AuthIntent.UpdateCode(it)) }
    }
}

@Composable
private fun AuthModeTabs(state: AuthUiState, strings: AuthStrings, onIntent: (AuthIntent) -> Unit) {
    val tabShape = RoundedCornerShape(AnkiTheme.dimens.radius)
    Row(
        modifier =
            Modifier
                .fillMaxWidth()
                .clip(tabShape)
                .background(AnkiTheme.colors.surfaceInput)
                .border(1.dp, AnkiTheme.colors.border, tabShape)
                .padding(4.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        AnkiButton(
            text = strings.signInTab,
            onClick = { onIntent(AuthIntent.SetMode(AuthMode.SignIn)) },
            modifier = Modifier.weight(1f),
            enabled = !state.busy,
            variant = if (state.mode == AuthMode.SignIn) AnkiButtonVariant.Primary else AnkiButtonVariant.Secondary,
        )
        AnkiButton(
            text = strings.signUpTab,
            onClick = { onIntent(AuthIntent.SetMode(AuthMode.SignUp)) },
            modifier = Modifier.weight(1f),
            enabled = !state.busy,
            variant = if (state.mode == AuthMode.SignUp) AnkiButtonVariant.Primary else AnkiButtonVariant.Secondary,
        )
    }
}

@Composable
private fun AuthSubmitSection(state: AuthUiState, strings: AuthStrings, onIntent: (AuthIntent) -> Unit) {
    val inCooldown = state.mode == AuthMode.SignUp && state.cooldownSeconds > 0
    val actionLabel =
        when {
            state.busy -> strings.working
            inCooldown -> strings.resendCooldownFmt(state.cooldownSeconds)
            state.mode == AuthMode.SignIn -> strings.signInButton
            state.mode == AuthMode.SignUp -> strings.signUpButton
            else -> strings.verifyButton
        }
    val submitIcon = if (state.mode == AuthMode.VerifyEmail) AnkiIconType.Shield else AnkiIconType.Connect
    AnkiButton(
        text = actionLabel,
        onClick = { onIntent(AuthIntent.Submit) },
        modifier = Modifier.fillMaxWidth(),
        enabled = !state.busy && !inCooldown,
        icon = if (state.busy || inCooldown) null else submitIcon,
    )
    if (state.mode == AuthMode.VerifyEmail) {
        AnkiButton(
            text = strings.backToSignIn,
            onClick = { onIntent(AuthIntent.SetMode(AuthMode.SignIn)) },
            modifier = Modifier.fillMaxWidth(),
            enabled = !state.busy,
            variant = AnkiButtonVariant.Secondary,
        )
    }
}
