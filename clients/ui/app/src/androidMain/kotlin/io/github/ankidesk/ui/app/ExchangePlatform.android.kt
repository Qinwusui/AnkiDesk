package io.github.ankidesk.ui.app

import android.content.ClipData
import android.content.ClipboardManager
import android.content.ContentProvider
import android.content.ContentValues
import android.content.Context
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.platform.LocalContext
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import io.github.ankidesk.session.ExchangeContent
import io.github.ankidesk.session.ExchangeKind
import java.io.File
import java.io.FileNotFoundException
import java.io.InputStream
import java.util.UUID

internal actual val clipboardSupported: Boolean = true

@Composable
internal actual fun rememberExchangePlatform(): ExchangePlatform {
    val context = LocalContext.current
    return remember(context) { AndroidExchangePlatform(context) }
}

private class AndroidExchangePlatform(private val context: Context) : ExchangePlatform {
    private val clipboard = context.getSystemService(ClipboardManager::class.java)

    override suspend fun readClipboard(kind: ExchangeKind): ExchangeContent? {
        val item = clipboard.primaryClip?.takeIf { it.itemCount > 0 }?.getItemAt(0) ?: return null
        val bytes =
            when (kind) {
                ExchangeKind.Text -> {
                    item.text?.toString()?.encodeToByteArray() ?: return null
                }

                ExchangeKind.Png -> {
                    val uri = item.uri?.takeIf { it.scheme == "content" } ?: return null
                    withContext(Dispatchers.IO) {
                        context.contentResolver
                            .openInputStream(uri)
                            ?.use { boundedRead(it, kind.maxBytes) }
                            ?.takeIf(::boundedPng)
                    } ?: return null
                }
            }
        return ExchangeContent(kind, bytes)
    }

    override suspend fun writeClipboard(content: ExchangeContent): Boolean {
        val data =
            when (content.kind) {
                ExchangeKind.Text -> {
                    ClipData.newPlainText("AnkiDesk", content.bytes.decodeToString(throwOnInvalidSequence = true))
                }

                ExchangeKind.Png -> {
                    if (!boundedPng(content.bytes)) return false
                    val name = "${UUID.randomUUID()}.png"
                    withContext(Dispatchers.IO) {
                        val directory = exchangeCache(context).apply { mkdirs() }
                        directory
                            .listFiles()
                            ?.filter { pngName.matches(it.name) }
                            ?.sortedByDescending(File::lastModified)
                            ?.drop(7)
                            ?.forEach { it.delete() }
                        File(directory, name).writeBytes(content.bytes)
                    }
                    val uri =
                        Uri
                            .Builder()
                            .scheme("content")
                            .authority("${context.packageName}.exchange.clipboard")
                            .appendPath(name)
                            .build()
                    ClipData.newUri(context.contentResolver, "AnkiDesk", uri)
                }
            }
        clipboard.setPrimaryClip(data)
        return true
    }

    override fun observeLocalClipboard(onChanged: () -> Unit): () -> Unit {
        val listener = ClipboardManager.OnPrimaryClipChangedListener { onChanged() }
        clipboard.addPrimaryClipChangedListener(listener)
        return { runCatching { clipboard.removePrimaryClipChangedListener(listener) } }
    }
}

private fun boundedRead(input: InputStream, max: Int): ByteArray? {
    val output = java.io.ByteArrayOutputStream()
    val chunk = ByteArray(8192)
    while (true) {
        val count = input.read(chunk)
        if (count < 0) return output.toByteArray()
        if (output.size() + count > max) return null
        output.write(chunk, 0, count)
    }
}

private fun exchangeCache(context: Context) = File(context.cacheDir, "exchange-clipboard")

private val pngName = Regex("[0-9a-f-]{36}\\.png")

/** Grant-by-URI read-only access to copies explicitly published by the user. */
class ExchangeClipboardProvider : ContentProvider() {
    override fun onCreate(): Boolean = true

    override fun getType(uri: Uri): String? = if (file(uri) != null) "image/png" else null

    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        val file = file(uri)?.takeIf { mode == "r" } ?: throw FileNotFoundException()
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
    }

    override fun query(uri: Uri, projection: Array<out String>?, selection: String?, args: Array<out String>?, sort: String?): Cursor? {
        val file = file(uri) ?: return null
        val columns = projection?.toList() ?: listOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE)
        return MatrixCursor(columns.toTypedArray(), 1).apply {
            addRow(
                columns.map { column ->
                    when (column) {
                        OpenableColumns.DISPLAY_NAME -> "AnkiDesk.png"
                        OpenableColumns.SIZE -> file.length()
                        else -> null
                    }
                },
            )
        }
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri? = null

    override fun delete(uri: Uri, selection: String?, args: Array<out String>?): Int = 0

    override fun update(uri: Uri, values: ContentValues?, selection: String?, args: Array<out String>?): Int = 0

    private fun file(uri: Uri): File? {
        val ctx = context ?: return null
        val name = uri.pathSegments.singleOrNull()?.takeIf(pngName::matches) ?: return null
        return File(exchangeCache(ctx), name).takeIf(File::isFile)
    }
}
