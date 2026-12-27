package io.github.ankidesk.ui.designsystem

/** Drives control sizes and type scale: pointer-first desktops versus touch-first devices. */
enum class AnkiFormFactor { Desktop, Mobile }

internal expect val platformFormFactor: AnkiFormFactor
