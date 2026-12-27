package io.github.ankidesk.ui.app

import android.content.ClipData
import android.content.ClipboardManager
import android.content.ContentResolver
import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.DocumentsContract.Document
import android.provider.MediaStore
import android.provider.OpenableColumns
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.session.FileTransport
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.security.MessageDigest
import java.util.Locale
import java.util.UUID

internal const val MEDIASTORE_DOWNLOADS_ROOT = "mediastore://downloads/AnkiDesk"
private const val MEDIASTORE_DOWNLOADS_RELATIVE = "Download/AnkiDesk/"

internal actual fun createTransferCenter(
    owner: SessionState.SignedIn,
    transport: FileTransport,
    parent: CoroutineScope,
    remoteLatency: () -> Long?,
    defaultDestination: () -> String?,
): TransferCenter? {
    val context = AndroidAppContext.requireContext()
    val dir = context.noBackupFilesDir.resolve("transfers/" + transferNamespace(owner))
    return StreamTransfers(
        transport = transport,
        store = AndroidTransferStorage(context, dir),
        directory = dir,
        parent = parent,
        remoteLatency = remoteLatency,
        defaultAutoReceiveDestination = { defaultDestination()?.takeIf(String::isNotBlank) ?: MEDIASTORE_DOWNLOADS_ROOT },
    )
}

private fun isMediaStoreRef(ref: String): Boolean = ref == MEDIASTORE_DOWNLOADS_ROOT || ref.startsWith("$MEDIASTORE_DOWNLOADS_ROOT/")

private fun mediaStoreRelativePath(ref: String): String {
    require(isMediaStoreRef(ref))
    if (ref == MEDIASTORE_DOWNLOADS_ROOT) return MEDIASTORE_DOWNLOADS_RELATIVE
    val segments = ref.removePrefix("$MEDIASTORE_DOWNLOADS_ROOT/").split('/')
    require(segments.isNotEmpty() && segments.all(::validComponent)) { "Invalid MediaStore path" }
    return MEDIASTORE_DOWNLOADS_RELATIVE + segments.joinToString("/") + "/"
}

private fun content(ref: String): Uri = Uri.parse(ref).also { require(it.scheme == ContentResolver.SCHEME_CONTENT) }

private fun Uri.document(context: Context): Uri =
    if (DocumentsContract.isTreeUri(this) && !DocumentsContract.isDocumentUri(context, this)) {
        DocumentsContract.buildDocumentUriUsingTree(this, DocumentsContract.getTreeDocumentId(this))
    } else {
        this
    }

internal class AndroidTransferStorage(private val context: Context, private val dir: File) : TransferStorage {
    private val resolver = context.contentResolver
    private val cm = context.getSystemService(ConnectivityManager::class.java)

    override fun mobile(): Boolean {
        val caps = cm.getNetworkCapabilities(cm.activeNetwork) ?: return false
        return caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) ||
            (caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN) && !caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED))
    }

    override fun background(task: FileTask?) = TransferNotification.update(context, task)

    override fun item(ref: String): LocalItem {
        val uri = content(ref).document(context)
        val directory = resolver.getType(uri) == Document.MIME_TYPE_DIR
        return resolver.query(uri, null, null, null, null)?.use { cursor ->
            check(cursor.moveToFirst())

            fun column(key: String): String? = cursor.getColumnIndex(key).takeIf { it >= 0 }?.let { cursor.getString(it) }
            val size =
                if (directory) {
                    0L
                } else {
                    column(OpenableColumns.SIZE)?.toLongOrNull()?.takeIf { it >= 0 }
                        ?: resolver
                            .openAssetFileDescriptor(
                                uri,
                                "r",
                            )?.use { it.length }
                            ?.takeIf { it >= 0 } ?: throw IOException("Unknown file length")
                }
            LocalItem(
                uri.toString(),
                requireNotNull(column(OpenableColumns.DISPLAY_NAME)),
                directory,
                size,
                column(Document.COLUMN_LAST_MODIFIED)?.toLongOrNull() ?: 0L,
            )
        } ?: throw IOException("Document unavailable")
    }

    override fun children(ref: String): List<LocalItem> {
        val uri = content(ref).document(context)
        val children = DocumentsContract.buildChildDocumentsUriUsingTree(uri, DocumentsContract.getDocumentId(uri))
        val cols =
            arrayOf(
                Document.COLUMN_DOCUMENT_ID,
                Document.COLUMN_DISPLAY_NAME,
                Document.COLUMN_MIME_TYPE,
                Document.COLUMN_SIZE,
                Document.COLUMN_LAST_MODIFIED,
            )
        return resolver.query(children, cols, null, null, null)?.use { c ->
            buildList {
                while (c.moveToNext()) {
                    require(size < MAX_ENTRIES)
                    val child = DocumentsContract.buildDocumentUriUsingTree(uri, c.getString(0)).toString()
                    val folder = c.getString(2) == Document.MIME_TYPE_DIR
                    add(
                        if (!folder &&
                            c.isNull(3)
                        ) {
                            item(child)
                        } else {
                            LocalItem(child, c.getString(1), folder, if (folder) 0L else c.getLong(3), c.getLong(4))
                        },
                    )
                }
            }
        } ?: throw IOException("Unable to list folder")
    }

    override fun read(ref: String): InputStream = resolver.openInputStream(content(ref)) ?: throw IOException("Cannot read document")

    override fun folderLabel(ref: String) =
        if (isMediaStoreRef(ref)) mediaStoreRelativePath(ref).removeSuffix("/") else item(ref).name

    override fun available(ref: String): Long = dir.usableSpace

    override fun stage(root: String, key: String): File {
        require(key.matches(Regex("[a-f0-9-]+")))
        return dir.resolve("$key.partial")
    }

    private fun target(root: String, parent: String): Uri {
        val base = content(root)
        val uri = content(parent).document(context)
        require(uri.authority == base.authority && DocumentsContract.getTreeDocumentId(uri) == DocumentsContract.getTreeDocumentId(base))
        return uri
    }

    override fun createFolder(root: String, parent: String, name: String): String {
        if (root == MEDIASTORE_DOWNLOADS_ROOT) {
            require(validComponent(name)) { "Invalid folder name" }
            mediaStoreRelativePath(parent)
            return "$parent/$name"
        }
        val folder = target(root, parent)
        return requireNotNull(DocumentsContract.createDocument(resolver, folder, Document.MIME_TYPE_DIR, name)).toString()
    }

    private fun existingMediaStoreNames(relativePath: String): Set<String> {
        val withoutSlash = relativePath.removeSuffix("/")
        val existing = hashSetOf<String>()
        val projection = arrayOf(MediaStore.MediaColumns.DISPLAY_NAME)
        val selection = "${MediaStore.MediaColumns.RELATIVE_PATH} = ? OR ${MediaStore.MediaColumns.RELATIVE_PATH} = ?"
        resolver.query(
            MediaStore.Downloads.EXTERNAL_CONTENT_URI,
            projection,
            selection,
            arrayOf(relativePath, withoutSlash),
            null,
        )?.use { cursor ->
            val col = cursor.getColumnIndex(MediaStore.MediaColumns.DISPLAY_NAME)
            if (col >= 0) {
                while (cursor.moveToNext()) {
                    cursor.getString(col)?.let { existing.add(it.lowercase(Locale.ROOT)) }
                }
            }
        }
        return existing
    }

    private suspend fun publishMediaStore(parent: String, name: String, stage: File, digest: ByteArray): String {
        require(validComponent(name)) { "Invalid file name" }
        if (dir.usableSpace - RESERVE_BYTES < stage.length()) throw LocalPause("space")
        val relativePath = mediaStoreRelativePath(parent)
        val existing = existingMediaStoreNames(relativePath)
        var ordinal = 0
        var targetName = name
        while (targetName.lowercase(Locale.ROOT) in existing) {
            targetName = uniqueName(name, ++ordinal)
        }
        val values =
            ContentValues().apply {
                put(MediaStore.MediaColumns.DISPLAY_NAME, targetName)
                put(MediaStore.MediaColumns.MIME_TYPE, "application/octet-stream")
                put(MediaStore.MediaColumns.RELATIVE_PATH, relativePath)
                put(MediaStore.MediaColumns.IS_PENDING, 1)
            }
        val inserted = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values) ?: throw IOException("MediaStore create failed")
        var published = false
        try {
            val bytes = ByteArray(128 * 1024)
            val check = MessageDigest.getInstance("SHA-256")
            requireNotNull(resolver.openOutputStream(inserted, "w")).use { out ->
                stage.inputStream().use { src ->
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val n = src.read(bytes)
                        if (n < 0) break
                        out.write(bytes, 0, n)
                    }
                }
            }
            requireNotNull(resolver.openInputStream(inserted)).use { src ->
                while (true) {
                    currentCoroutineContext().ensureActive()
                    val n = src.read(bytes)
                    if (n < 0) break
                    check.update(bytes, 0, n)
                }
            }
            if (!MessageDigest.isEqual(check.digest(), digest)) throw LocalPause("checksum")
            val updated =
                resolver.update(
                    inserted,
                    ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) },
                    null,
                    null,
                )
            if (updated != 1) throw IOException("MediaStore finalize failed")
            published = true
            stage.delete()
            return inserted.toString()
        } finally {
            if (!published) runCatching { resolver.delete(inserted, null, null) }
        }
    }

    override suspend fun publish(root: String, parent: String, name: String, stage: File, digest: ByteArray): String {
        if (root == MEDIASTORE_DOWNLOADS_ROOT) return publishMediaStore(parent, name, stage, digest)
        val folder = target(root, parent)
        if (dir.usableSpace - RESERVE_BYTES < stage.length()) throw LocalPause("space")
        val temp =
            DocumentsContract.createDocument(
                resolver,
                folder,
                "application/octet-stream",
                "AnkiDesk-${UUID.randomUUID()}.partial",
            ) ?: throw IOException("Create failed")
        var published = false
        try {
            val bytes = ByteArray(128 * 1024)
            val check = MessageDigest.getInstance("SHA-256")
            requireNotNull(resolver.openOutputStream(temp, "w")).use { out ->
                stage.inputStream().use { src ->
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val n = src.read(bytes)
                        if (n < 0) break
                        out.write(bytes, 0, n)
                    }
                }
            }
            read(temp.toString()).use { src ->
                while (true) {
                    currentCoroutineContext().ensureActive()
                    val n = src.read(bytes)
                    if (n < 0) break
                    check.update(bytes, 0, n)
                }
            }
            if (!MessageDigest.isEqual(check.digest(), digest)) throw LocalPause("checksum")
            val result = DocumentsContract.renameDocument(resolver, temp, name) ?: throw IOException("Rename failed")
            published = true
            stage.delete()
            return result.toString()
        } finally {
            if (!published) runCatching { DocumentsContract.deleteDocument(resolver, temp) }
        }
    }
}

/** ACTION_SEND is a draft, never an instruction to connect or begin sending. */
object AndroidFileShares {
    internal val pending = MutableStateFlow<List<String>>(emptyList())

    @Suppress("DEPRECATION")
    fun offer(intent: Intent?) {
        if (intent == null || intent.action !in setOf(Intent.ACTION_SEND, Intent.ACTION_SEND_MULTIPLE)) return
        val uris =
            buildList<Uri> {
                intent.clipData?.let { clip -> repeat(clip.itemCount) { clip.getItemAt(it).uri?.let(::add) } }
                if (intent.action == Intent.ACTION_SEND) {
                    intent.getParcelableExtra<Uri>(Intent.EXTRA_STREAM)?.let(::add)
                } else {
                    intent.getParcelableArrayListExtra<Uri>(Intent.EXTRA_STREAM)?.let(::addAll)
                }
            }
        pending.value = uris.filter { it.scheme == "content" }.distinct().map { it.toString() }
    }
}

@Composable
internal actual fun transferTools(onFiles: (List<String>, Boolean) -> Unit, onDestination: (String) -> Unit): TransferTools {
    val context = LocalContext.current
    val resolver = context.contentResolver
    val clipboard = context.getSystemService(ClipboardManager::class.java)

    fun retain(uri: Uri, write: Boolean = false): String {
        val flags = Intent.FLAG_GRANT_READ_URI_PERMISSION or (if (write) Intent.FLAG_GRANT_WRITE_URI_PERMISSION else 0)
        runCatching { resolver.takePersistableUriPermission(uri, flags) }
        return uri.toString()
    }
    val permissions = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { }
    val file =
        rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
            if (uris.isNotEmpty()) onFiles(uris.map { retain(it) }, false)
        }
    val tree =
        rememberLauncherForActivityResult(
            ActivityResultContracts.OpenDocumentTree(),
        ) { uri -> uri?.let { onFiles(listOf(retain(it)), false) } }
    val target =
        rememberLauncherForActivityResult(
            ActivityResultContracts.OpenDocumentTree(),
        ) { uri -> uri?.let { onDestination(retain(it, true)) } }
    val shares by AndroidFileShares.pending.collectAsState()
    LaunchedEffect(shares) {
        if (shares.isNotEmpty() && AndroidFileShares.pending.compareAndSet(shares, emptyList())) onFiles(shares, false)
    }
    return TransferTools(
        { file.launch(arrayOf("*/*")) },
        { tree.launch(null) },
        { target.launch(null) },
        {
            val clip = clipboard.primaryClip
            val items =
                if (clip ==
                    null
                ) {
                    emptyList()
                } else {
                    (0 until clip.itemCount).mapNotNull {
                        clip
                            .getItemAt(it)
                            .uri
                            ?.takeIf { uri -> uri.scheme == "content" }
                            ?.toString()
                    }
                }
            if (items.isNotEmpty()) onFiles(items, true)
            items.isNotEmpty()
        },
        { ref ->
            runCatching {
                clipboard.setPrimaryClip(ClipData.newUri(resolver, "AnkiDesk", content(ref)))
                true
            }.getOrDefault(false)
        },
        { ref ->
            runCatching { context.startActivity(Intent(Intent.ACTION_VIEW, content(ref)).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)) }
            Unit
        },
        enableNotifications = {
            if (android.os.Build.VERSION.SDK_INT >= 33) permissions.launch(android.Manifest.permission.POST_NOTIFICATIONS)
        },
    )
}

@Composable
internal actual fun Modifier.fileDrop(onFiles: (List<String>, Boolean) -> Unit): Modifier = this
