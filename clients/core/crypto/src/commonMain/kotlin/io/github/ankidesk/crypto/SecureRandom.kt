package io.github.ankidesk.crypto

/** Returns [size] bytes from the platform's cryptographically secure random generator. */
expect fun secureRandomBytes(size: Int): ByteArray
