package io.github.ankidesk.ui.app

import java.io.File
import java.io.InputStream
import java.nio.file.FileAlreadyExistsException
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS
import java.nio.file.Path
import java.nio.file.attribute.BasicFileAttributes

internal object FileTestStorage : TransferStorage {
    override fun item(ref: String): LocalItem {
        val p = Path.of(ref).toAbsolutePath().normalize()
        val stat = Files.readAttributes(p, BasicFileAttributes::class.java, NOFOLLOW_LINKS)
        require(!stat.isSymbolicLink && (stat.isRegularFile || stat.isDirectory)) { "Unsupported file type" }
        return LocalItem(
            p.toString(),
            p.fileName.toString(),
            stat.isDirectory,
            if (stat.isDirectory) 0L else stat.size(),
            stat.lastModifiedTime().toMillis(),
        )
    }

    override fun children(ref: String): List<LocalItem> =
        Files.newDirectoryStream(Path.of(ref)).use { files ->
            files
                .asSequence()
                .take(MAX_ENTRIES + 1)
                .map { item(it.toString()) }
                .toList()
        }

    override fun read(ref: String): InputStream = Files.newInputStream(Path.of(ref), NOFOLLOW_LINKS)

    override fun available(ref: String) = File(ref).usableSpace

    override fun folderLabel(ref: String) = Path.of(ref).toRealPath().toString()

    private fun parent(root: String, dir: String): Path {
        val base = Path.of(root).toAbsolutePath().normalize()
        val target = Path.of(dir).toAbsolutePath().normalize()
        require(
            base.toRealPath() == base &&
                target.startsWith(
                    base,
                ) && target.toRealPath() == target && Files.isDirectory(target, NOFOLLOW_LINKS),
        ) {
            "Choose a real destination folder; links are not allowed"
        }
        return target
    }

    override fun stage(root: String, key: String): File {
        require(key.matches(Regex("[a-f0-9-]+")))
        val temp = parent(root, root).resolve(".ankidesk-$key.partial")
        if (Files.exists(temp, NOFOLLOW_LINKS)) require(Files.isRegularFile(temp, NOFOLLOW_LINKS))
        return temp.toFile()
    }

    override fun createFolder(root: String, parent: String, name: String): String = create(root, parent, name) { Files.createDirectory(it) }

    override suspend fun publish(root: String, parent: String, name: String, stage: File, digest: ByteArray): String {
        require(stage.toPath().parent == Path.of(root) && Files.isRegularFile(stage.toPath(), NOFOLLOW_LINKS))
        val target =
            create(root, parent, name) { path ->
                // Atomic no-replace publication on the same volume; never resolve through an existing target.
                try {
                    Files.createLink(path, stage.toPath())
                } catch (_: UnsupportedOperationException) {
                    Files.move(stage.toPath(), path)
                }
            }
        stage.delete()
        return target
    }

    private fun create(root: String, dir: String, name: String, operation: (Path) -> Unit): String {
        val base = parent(root, dir)
        for (i in 0..MAX_ENTRIES) {
            val path = base.resolve(uniqueName(name, i))
            try {
                operation(path)
                return path.toString()
            } catch (_: FileAlreadyExistsException) {
                continue
            }
        }
        error("Too many name collisions")
    }
}
