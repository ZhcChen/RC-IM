import groovy.json.JsonOutput
import org.gradle.api.artifacts.component.ModuleComponentIdentifier
import java.io.File
import java.nio.file.Files
import java.security.MessageDigest

fun sha256(file: File): String {
    val digest = MessageDigest.getInstance("SHA-256")
    file.inputStream().use { input ->
        val buffer = ByteArray(8192)
        while (true) {
            val count = input.read(buffer)
            if (count < 0) break
            digest.update(buffer, 0, count)
        }
    }
    return digest.digest().joinToString("") { "%02x".format(it.toInt() and 0xff) }
}

fun isGradleInput(path: String): Boolean {
    val name = path.substringAfterLast('/')
    return name.matches(Regex(".*\\.gradle(?:\\.kts)?$")) ||
        name == "gradle.properties" || name == "gradlew" || name == "gradlew.bat" ||
        name.endsWith(".lockfile") || name == "verification-metadata.xml" || name.endsWith(".toml") ||
        path.startsWith("gradle/wrapper/")
}

fun gradleInputHashes(): List<Map<String, String>> {
    val repositoryRoot = rootProject.projectDir.parentFile.toPath().toRealPath()
    val sourceRoot = rootProject.projectDir.toPath().toRealPath()
    val inputs = mutableListOf<Map<String, String>>()
    fun visit(directory: File) {
        val children = directory.listFiles() ?: error("Unable to inspect Android Gradle source tree: $directory")
        children.sortedBy { it.name }.forEach { child ->
            require(!Files.isSymbolicLink(child.toPath())) { "Android Gradle source tree cannot contain symlinks" }
            if (child.isDirectory) {
                if (child.name == "buildSrc") error("Android buildSrc dependency logic cannot be statically resolved")
                if (child.name != "build" && child.name != ".gradle") visit(child)
            } else if (child.isFile) {
                val androidPath = sourceRoot.relativize(child.toPath()).toString().replace(File.separatorChar, '/')
                if (!isGradleInput(androidPath)) return@forEach
                if (child.name.matches(Regex(".*\\.gradle(?:\\.kts)?$")) &&
                    Regex("\\bincludeBuild\\s*\\(").containsMatchIn(child.readText())) {
                    error("Android included Gradle builds cannot be statically resolved")
                }
                val path = repositoryRoot.relativize(child.toPath().toRealPath()).toString().replace(File.separatorChar, '/')
                inputs += linkedMapOf("path" to path, "sha256" to sha256(child))
            } else {
                error("Android Gradle source tree contains a non-regular file: $child")
            }
        }
    }
    visit(sourceRoot.toFile())
    require(inputs.any { it["path"] == "android-app/build.gradle" || it["path"] == "android-app/build.gradle.kts" }) {
        "Android Gradle root build script is missing"
    }
    return inputs.sortedBy { it.getValue("path") }
}

val localAarResolutionOutput = layout.buildDirectory.file("reports/local-aar-resolution.json")
val gradleInputFiles = rootProject.fileTree(rootProject.projectDir) {
    include("**/*.gradle", "**/*.gradle.kts", "**/gradle.properties", "**/*.lockfile")
    include("**/verification-metadata.xml", "**/*.toml", "**/gradlew", "**/gradlew.bat", "gradle/wrapper/**")
    exclude("**/build/**", "**/.gradle/**")
}
tasks.register("resolveLocalAarDependencySet") {
    val runtimeClasspath = configurations.named("releaseRuntimeClasspath")
    inputs.files(runtimeClasspath)
    inputs.files(gradleInputFiles)
    outputs.file(localAarResolutionOutput)
    doLast {
        val repositoryRoot = rootProject.projectDir.parentFile.canonicalFile.toPath()
        val vendorRoot = rootProject.file("vendor").canonicalFile.toPath()
        val moduleArtifactCache = gradle.gradleUserHomeDir.resolve("caches/modules-2/files-2.1").canonicalFile.toPath()
        val artifacts = runtimeClasspath.get().incoming.artifacts.artifacts.mapNotNull { artifact ->
            if (!artifact.file.extension.equals("aar", ignoreCase = true)) return@mapNotNull null

            val file = artifact.file.canonicalFile
            val path = file.toPath()
            val cachedRemoteModule = artifact.id.componentIdentifier is ModuleComponentIdentifier && path.startsWith(moduleArtifactCache)
            if (cachedRemoteModule) return@mapNotNull null

            require(path.startsWith(vendorRoot)) {
                "Local AAR must resolve under android-app/vendor: ${artifact.id.displayName} (${file.path})"
            }
            val relativePath = repositoryRoot.relativize(path).toString().replace(File.separatorChar, '/')
            require(relativePath.startsWith("android-app/vendor/")) {
                "Local AAR must resolve under android-app/vendor: ${artifact.id.displayName} ($relativePath)"
            }
            linkedMapOf("path" to relativePath, "sha256" to sha256(file))
        }.sortedBy { it.getValue("path") }

        val paths = artifacts.map { it.getValue("path") }
        require(paths.distinct().size == paths.size) { "Gradle resolved duplicate local AAR paths" }
        val output = localAarResolutionOutput.get().asFile
        output.parentFile.mkdirs()
        output.writeText(JsonOutput.prettyPrint(JsonOutput.toJson(linkedMapOf(
            "schema_version" to 1,
            "configuration" to "releaseRuntimeClasspath",
            "gradle_inputs" to gradleInputHashes(),
            "artifacts" to artifacts,
        ))) + "\n")
    }
}
