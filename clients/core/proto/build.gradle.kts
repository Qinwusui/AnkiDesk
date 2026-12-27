plugins {
    id("ankidesk.kmp-library")
    id("ankidesk.wire")
}

// Kotlin classes are generated from the definitions shared with the Go server.
wire {
    sourcePath {
        srcDir(rootDir.resolve("../proto").path)
    }
    kotlin {}
}
