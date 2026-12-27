package io.github.ankidesk.proto

import okio.ByteString.Companion.decodeHex
import io.github.ankidesk.proto.signal.v1.ClientMessage
import io.github.ankidesk.proto.signal.v1.Ping
import kotlin.test.Test
import kotlin.test.assertEquals

class SignalGoldenTest {
    // Wire encoding of ClientMessage{ping: Ping{nonce: 7}}.
    // The Go test in server/internal/pb asserts the same bytes.
    private val pingGolden = "12020807"

    @Test
    fun clientPingMatchesGoldenBytes() {
        val message = ClientMessage(ping = Ping(nonce = 7))
        assertEquals(pingGolden, message.encodeByteString().hex())
        assertEquals(message, ClientMessage.ADAPTER.decode(pingGolden.decodeHex()))
    }
}
