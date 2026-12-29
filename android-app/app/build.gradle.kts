import groovy.json.JsonSlurper
import groovy.json.JsonOutput
import org.jetbrains.kotlin.gradle.dsl.JvmTarget
import org.gradle.testing.jacoco.tasks.JacocoCoverageVerification
import org.gradle.testing.jacoco.tasks.JacocoReport
import java.io.File
import java.nio.file.Files
import java.security.MessageDigest
import java.util.zip.ZipFile

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.plugin.compose")
    id("org.jetbrains.kotlin.plugin.serialization")
    id("com.google.devtools.ksp")
    jacoco
}

dependencyLocking {
    lockAllConfigurations()
}

// google-services.json 含 Firebase 项目配置，不入库。仅当该文件存在时才应用插件：
// 缺失时（CI、其他开发者、单测构建）仍可编译，FCM 在运行时因 FirebaseApp 未初始化而自动不可用。
// 生产环境 2 打包脚本负责在构建前放入该文件，见 docs/reference/operations/android-fcm-push.md。
if (file("google-services.json").isFile) {
    apply(plugin = "com.google.gms.google-services")
}

val nativeInventoryFile = rootProject.file("vendor/inventory.json")
val hasNativeInventory = nativeInventoryFile.isFile
val nativeInventory = if (hasNativeInventory) JsonSlurper().parse(nativeInventoryFile) as Map<*, *> else null
val nativeArtifacts: List<*> =
    if (nativeInventory != null) {
        require(nativeInventory["schema_version"] == 2) { "Unsupported local native inventory schema" }
        (nativeInventory["artifacts"] as List<*>).also {
            require(it.isNotEmpty()) { "Expected local native AAR inventory" }
        }
    } else {
        emptyList<Any?>()
    }
fun fileSha256(file: File): String {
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
val nativeAars = nativeArtifacts.map { raw ->
    val artifact = raw as Map<*, *>
    val path = artifact["path"] as String
    require(path.startsWith("android-app/vendor/") && path.endsWith(".aar") && !path.contains('\\') &&
        path.split('/').none { it.isEmpty() || it == "." || it == ".." }) {
        "Unsafe local native AAR path: $path"
    }
    val file = rootProject.file(path.removePrefix("android-app/"))
    val sourceRootPath = rootProject.projectDir.toPath().toAbsolutePath().normalize()
    var current = sourceRootPath
    sourceRootPath.relativize(file.toPath().toAbsolutePath().normalize()).forEach { segment ->
        current = current.resolve(segment)
        require(!Files.isSymbolicLink(current)) { "Vendored native AAR path contains a symlink: $path" }
    }
    require(file.isFile) { "Vendored native AAR is missing or unsafe: $path" }
    val vendorRoot = rootProject.file("vendor").canonicalFile.toPath()
    require(file.canonicalFile.toPath().startsWith(vendorRoot)) { "Vendored native AAR resolves outside vendor: $path" }
    require(fileSha256(file) == artifact["sha256"]) { "Vendored native AAR has changed: $path" }
    path to file
}
fun isGradleInput(path: String): Boolean {
    val name = path.substringAfterLast('/')
    return name.matches(Regex(".*\\.gradle(?:\\.kts)?$")) ||
        name == "gradle.properties" ||
        name == "gradlew" ||
        name == "gradlew.bat" ||
        name.endsWith(".lockfile") ||
        name == "verification-metadata.xml" ||
        name.endsWith(".toml") ||
        path.startsWith("gradle/wrapper/")
}

fun gradleInputHashes(): List<Map<String, String>> {
    val repositoryRoot = rootProject.projectDir.parentFile.toPath().toRealPath()
    val sourceRoot = rootProject.projectDir.toPath().toRealPath()
    val sources = mutableListOf<Map<String, String>>()
    fun visit(directory: File) {
        val children = directory.listFiles() ?: error("Unable to inspect Android Gradle source tree: $directory")
        children.sortedBy { it.name }.forEach { child ->
            require(!Files.isSymbolicLink(child.toPath())) { "Android Gradle source tree cannot contain symlinks" }
            if (child.isDirectory) {
                if (child.name == "buildSrc") error("Android buildSrc dependency logic cannot be statically resolved")
                if (child.name != "build" && child.name != ".gradle") visit(child)
            } else if (child.isFile) {
                val path = repositoryRoot.relativize(child.toPath().toRealPath()).toString().replace(File.separatorChar, '/')
                if (isGradleInput(sourceRoot.relativize(child.toPath()).toString().replace(File.separatorChar, '/'))) {
                    if (child.name.matches(Regex(".*\\.gradle(?:\\.kts)?$")) &&
                        Regex("\\bincludeBuild\\s*\\(").containsMatchIn(child.readText())) {
                        error("Android included Gradle builds cannot be statically resolved")
                    }
                    sources += linkedMapOf("path" to path, "sha256" to fileSha256(child))
                }
            } else {
                error("Android Gradle source tree contains a non-regular file: $child")
            }
        }
    }
    visit(sourceRoot.toFile())
    require(sources.any { it["path"] == "android-app/build.gradle" || it["path"] == "android-app/build.gradle.kts" }) {
        "Android Gradle root build script is missing"
    }
    return sources.sortedBy { it.getValue("path") }
}

apply(from = "../gradle/local-aar-resolution.gradle.kts")

val localAarResolutionReport = layout.buildDirectory.file("reports/local-aar-resolution.json")
val resolveLocalAarDependencySet = tasks.named("resolveLocalAarDependencySet")
val localAarEvidenceFile = rootProject.file("vendor/native-review-evidence/local-aar-dependency-set.json")
val gradleInputFiles = rootProject.fileTree(rootProject.projectDir) {
    include("**/*.gradle", "**/*.gradle.kts", "**/gradle.properties", "**/*.lockfile")
    include("**/verification-metadata.xml", "**/*.toml", "**/gradlew", "**/gradlew.bat", "gradle/wrapper/**")
    exclude("**/build/**", "**/.gradle/**")
}
val generateLocalAarEvidence = tasks.register("generateLocalAarDependencyEvidence") {
    dependsOn(resolveLocalAarDependencySet)
    inputs.files(gradleInputFiles)
    if (hasNativeInventory) inputs.file(nativeInventoryFile)
    inputs.file(localAarResolutionReport)
    if (hasNativeInventory) outputs.file(localAarEvidenceFile)
    doLast {
        val expected = nativeAars.associate { (path, file) -> path to fileSha256(file) }
        val resolution = JsonSlurper().parse(localAarResolutionReport.get().asFile) as Map<*, *>
        require(resolution["schema_version"] == 1 && resolution["configuration"] == "releaseRuntimeClasspath") {
            "Unsupported Gradle local AAR resolution report"
        }
        val resolvedGradleInputs = resolution["gradle_inputs"] as? List<*>
            ?: error("Gradle resolver report is missing its input manifest")
        require(resolvedGradleInputs == gradleInputHashes()) {
            "Gradle resolver and inventory input collectors disagree"
        }
        val resolved = (resolution["artifacts"] as List<*>).map { raw ->
            val artifact = raw as Map<*, *>
            val path = artifact["path"] as String
            val file = rootProject.file(path.removePrefix("android-app/"))
            path to file
        }.sortedBy { it.first }
        require(resolved.map { it.first }.distinct().size == resolved.size) { "Gradle resolved duplicate local AAR paths" }
        require(resolved.associate { (path, file) -> path to fileSha256(file) } == expected) {
            "Gradle releaseRuntimeClasspath local AAR set differs from vendor inventory"
        }
        if (!hasNativeInventory) return@doLast
        nativeAars.forEach { (path, file) ->
            val artifact = nativeArtifacts.single { (it as Map<*, *>)["path"] == path } as Map<*, *>
            val expectedEntries = (artifact["entries"] as List<*>).associate { raw ->
                val entry = raw as Map<*, *>
                (entry["path"] as String) to (entry["sha256"] as String)
            }
            ZipFile(file).use { zip ->
                val actual = zip.entries().asSequence().toList()
                require(actual.size == expectedEntries.size && actual.map { it.name }.toSet() == expectedEntries.keys) {
                    "AAR entries differ from the supplier inventory: $path"
                }
                actual.forEach { entry ->
                    val digest = MessageDigest.getInstance("SHA-256")
                    zip.getInputStream(entry).use { input ->
                        val buffer = ByteArray(8192)
                        while (true) {
                            val count = input.read(buffer)
                            if (count < 0) break
                            digest.update(buffer, 0, count)
                        }
                    }
                    val hash = digest.digest().joinToString("") { "%02x".format(it.toInt() and 0xff) }
                    require(hash == expectedEntries[entry.name]) { "AAR entry changed: $path!${entry.name}" }
                }
            }
        }
        localAarEvidenceFile.parentFile.mkdirs()
        val report = linkedMapOf(
            "schema_version" to 2,
            "configuration" to "releaseRuntimeClasspath",
            "gradle_inputs" to resolvedGradleInputs,
            "artifacts" to resolved.map { (path, file) -> linkedMapOf("path" to path, "sha256" to fileSha256(file)) },
        )
        localAarEvidenceFile.writeText(JsonOutput.prettyPrint(JsonOutput.toJson(report)) + "\n")
    }
}
val verifyLocalAarInventory = tasks.register("verifyLocalAarInventory") {
    dependsOn(generateLocalAarEvidence)
    if (hasNativeInventory) {
        inputs.file(nativeInventoryFile)
        inputs.file(localAarEvidenceFile)
    }
    doLast {
        if (!hasNativeInventory) return@doLast
        val inv = nativeInventory ?: error("Native inventory missing")
        val dependencySet = inv["gradle_dependency_set"] as Map<*, *>
        val evidencePath = "android-app/vendor/native-review-evidence/local-aar-dependency-set.json"
        require(dependencySet["path"] == evidencePath) { "Native inventory references an unexpected Gradle evidence path" }
        val report = JsonSlurper().parse(localAarEvidenceFile) as Map<*, *>
        val recordedGradleInputs = report["gradle_inputs"] as? List<*>
        require(recordedGradleInputs == gradleInputHashes()) { "Gradle dependency evidence input hashes are stale" }
        require(dependencySet["sha256"] == fileSha256(localAarEvidenceFile)) { "Native inventory Gradle dependency evidence hash is stale" }
    }
}
// 012 T007：离线 AAR 校验不再挂在每次 preBuild（日常 debug 构建与单测不执行）。
// release 变体的 assemble/lint/单测都经过 preReleaseBuild，因此 android-app.build.release*、
// scripts/release/ 候选流程仍在构建前校验；提交前 android-app.check.full 与 android-app.verify.release 显式调用。
tasks.matching { it.name == "preReleaseBuild" }.configureEach { dependsOn(verifyLocalAarInventory) }

// 012 T007：JaCoCo 插桩与报告只在显式请求覆盖率时开启：-Predcode.coverage=true（android-app.coverage、
// android-app.check.full），或命令行直接请求 coverage*/jacoco* 任务。日常 testDebugUnitTest 不插桩、不出报告。
val coverageRequested =
    providers.gradleProperty("redcode.coverage").orNull?.toBoolean() == true ||
        gradle.startParameter.taskNames.any { name ->
            val task = name.substringAfterLast(':')
            task.startsWith("coverage", ignoreCase = true) || task.startsWith("jacoco", ignoreCase = true)
        }

// 分发渠道：direct = 官网/后台分发（应用内下载 APK 并交给系统安装器，默认）；
// play = Google Play 渠道包（合并后的 manifest 移除 REQUEST_INSTALL_PACKAGES，更新只跳转 Play 商品页）。
// 只切换 Gradle 属性，不引入 productFlavor，assembleRelease / bundleRelease 等任务名保持不变。
val redcodeDistribution = providers.gradleProperty("redcode.distribution").orNull?.trim().orEmpty().ifEmpty { "direct" }
require(redcodeDistribution == "direct" || redcodeDistribution == "play") {
    "Unsupported redcode.distribution: $redcodeDistribution (supported: direct, play)"
}

android {
    namespace = "com.redcode.im.androidapp"
    compileSdk = 37

    defaultConfig {
        // applicationId 按生产环境 2 域名 imchatly.com 反写；namespace（源码包/R/BuildConfig）保持不变。
        applicationId = "com.imchatly.redcodeim"
        minSdk = 24
        targetSdk = 36
        versionCode = 434
        versionName = "4.0.23"
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"

        val apiBaseUrl = providers.gradleProperty("redcode.apiBaseUrl").orElse("https://api.example.com")
        val wsUrl = providers.gradleProperty("redcode.wsUrl").orElse("wss://api.example.com/ws")
        val useRemoteAuth = providers.gradleProperty("redcode.useRemoteAuth").orElse("true")
        val devPrefill = providers.gradleProperty("redcode.devPrefill").orElse("true")
        val devAccountName = providers.gradleProperty("redcode.devAccountName").orElse("loadtest000")
        val devPassword = providers.gradleProperty("redcode.devPassword").orElse("Aa12345678")
        buildConfigField("String", "REDCODE_API_BASE_URL", "\"${apiBaseUrl.get()}\"")
        buildConfigField("String", "REDCODE_WS_URL", "\"${wsUrl.get()}\"")
        buildConfigField("boolean", "REDCODE_USE_REMOTE_AUTH", useRemoteAuth.get())
        buildConfigField("boolean", "REDCODE_DEV_PREFILL", devPrefill.get())
        buildConfigField("String", "REDCODE_DEV_ACCOUNT_NAME", "\"${devAccountName.get()}\"")
        buildConfigField("String", "REDCODE_DEV_PASSWORD", "\"${devPassword.get()}\"")
        // 011 FR-030 版本形态：-Predcode.edition=normal（默认，正常版）| es（西语固定版）。不引入 productFlavors，打两个包就构建两次。
        val edition = providers.gradleProperty("redcode.edition").orNull?.trim()?.ifEmpty { null } ?: "normal"
        require(edition in setOf("normal", "es")) {
            "Unsupported redcode.edition: $edition (supported: normal, es)"
        }
        buildConfigField("String", "REDCODE_EDITION", "\"$edition\"")
        buildConfigField("String", "REDCODE_DISTRIBUTION", "\"$redcodeDistribution\"")

        providers.gradleProperty("redcode.abis").orNull?.split(',')?.map { it.trim() }?.filter { it.isNotEmpty() }
            ?.takeIf { it.isNotEmpty() }
            ?.let { abis -> ndk { abiFilters += abis } }
    }

    // 内置语音模型：目录不入库，构建时按本地 manifest 逐文件校验 size/sha256。
    providers.gradleProperty("redcode.bundledVoiceModelAssets").orNull?.let { assetsDirPath ->
        val assetsDir = File(assetsDirPath).absoluteFile
        val manifest = JsonSlurper().parse(rootProject.file("voice-model-manifest.json")) as Map<*, *>
        val modelName = (manifest["prefix"] as String).substringAfterLast('/')
        val files = manifest["files"] as Map<*, *>
        files.forEach { (name, meta) ->
            val file = File(assetsDir, "voice-model/$modelName/$name")
            val expected = meta as Map<*, *>
            require(file.isFile) { "内置语音模型缺少文件：${file.path}" }
            require(file.length() == (expected["size"] as Number).toLong()) { "内置语音模型大小不符：$name" }
            require(fileSha256(file) == expected["sha256"]) { "内置语音模型 sha256 不符：$name" }
        }
        sourceSets.getByName("main").assets.srcDir(assetsDir)
    }

    buildFeatures {
        compose = true
        buildConfig = true
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
        isCoreLibraryDesugaringEnabled = true
    }

    kotlin {
        jvmToolchain(21)
        compilerOptions {
            jvmTarget.set(JvmTarget.JVM_17)
        }
    }

    val unsignedRelease = providers.gradleProperty("redcode.unsignedRelease").orNull == "true"
    // -Predcode.signingProfile=prod2 选择生产环境 2 签名（signing/prod2-signing.json，未入库）；默认沿用 release-signing.json。
    val signingProfile = providers.gradleProperty("redcode.signingProfile").orNull?.trim().orEmpty()
    require(signingProfile.isEmpty() || signingProfile == "prod2") {
        "Unsupported redcode.signingProfile: $signingProfile (supported: prod2)"
    }
    val releaseSigningConfigFile = rootProject.file(
        if (signingProfile == "prod2") "signing/prod2-signing.json" else "signing/release-signing.json",
    )
    val releaseSigningProperties: Map<String, String>
    val releaseKeystoreFile: File?
    if (unsignedRelease) {
        releaseSigningProperties = emptyMap()
        releaseKeystoreFile = null
    } else {
        require(releaseSigningConfigFile.isFile) {
            "Android release signing config is missing: ${releaseSigningConfigFile.path}"
        }

        val signingConfig = JsonSlurper().parse(releaseSigningConfigFile) as? Map<*, *>
            ?: throw GradleException("Android release signing config must be a JSON object")
        val requiredKeys = listOf("storeFile", "storePassword", "keyAlias", "keyPassword")
        releaseSigningProperties = requiredKeys.associateWith { key ->
            (signingConfig[key] as? String)?.takeIf { it.isNotBlank() }
                ?: throw GradleException("Android release signing config is missing $key")
        }

        val signingDirectory = releaseSigningConfigFile.parentFile.toPath().toAbsolutePath().normalize()
        val configuredStoreFile = releaseSigningProperties.getValue("storeFile")
        val resolvedStoreFile = signingDirectory.resolve(configuredStoreFile).normalize()
        require(!File(configuredStoreFile).isAbsolute && resolvedStoreFile.startsWith(signingDirectory)) {
            "Android release signing storeFile must remain inside ${releaseSigningConfigFile.parent}"
        }
        releaseKeystoreFile = resolvedStoreFile.toFile()
        require(releaseKeystoreFile.isFile) {
            "Android release keystore is missing: ${releaseKeystoreFile.path}"
        }
    }

    signingConfigs {
        if (releaseKeystoreFile != null) {
            create("release") {
                storeFile = releaseKeystoreFile
                storePassword = releaseSigningProperties.getValue("storePassword")
                keyAlias = releaseSigningProperties.getValue("keyAlias")
                keyPassword = releaseSigningProperties.getValue("keyPassword")
                storeType = "JKS"
                enableV1Signing = true
                enableV2Signing = true
            }
        }
    }

    buildTypes {
        debug {
            enableUnitTestCoverage = coverageRequested
        }
        release {
            isMinifyEnabled = true
            signingConfigs.findByName("release")?.let { signingConfig = it }
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro",
            )
        }
    }

    testOptions {
        unitTests.isIncludeAndroidResources = true
    }
}

androidComponents {
    onVariants { variant ->
        if (redcodeDistribution == "play") {
            // Play 渠道叠加 src/play/AndroidManifest.xml（tools:node="remove"）去掉自更新安装权限。
            variant.sources.manifests.addStaticManifestFile("src/play/AndroidManifest.xml")
        }
    }
}

dependencies {
    val composeBom = platform("androidx.compose:compose-bom:2026.09.00")
    implementation(composeBom)
    androidTestImplementation(composeBom)

    implementation("androidx.activity:activity-compose:1.13.0")
    implementation("androidx.core:core-ktx:1.19.1")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.11.0")
    implementation("androidx.lifecycle:lifecycle-viewmodel-compose:2.11.0")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.ui:ui-tooling-preview")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-extended")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.11.0")
    implementation("org.jetbrains.kotlinx:kotlinx-serialization-json:1.13.0")
    implementation("com.squareup.okhttp3:okhttp:5.5.1")
    // 消息正文链接应用内打开（Custom Tabs）；无可用浏览器时回退为复制链接。
    implementation("androidx.browser:browser:1.10.0")
    implementation("com.google.zxing:core:3.5.4")
    // 011 T027：大表情动效（ui-v4 导出的 Lottie JSON）；Airbnb 官方库，Maven Central 发布。
    implementation("com.airbnb.android:lottie-compose:6.7.1")
    implementation("androidx.camera:camera-core:1.7.0")
    implementation("androidx.camera:camera-camera2:1.7.0")
    implementation("androidx.camera:camera-lifecycle:1.7.0")
    implementation("androidx.camera:camera-view:1.7.0")
    coreLibraryDesugaring("com.android.tools:desugar_jdk_libs:2.1.5")
    implementation("androidx.datastore:datastore-preferences:1.3.0")
    implementation("androidx.room:room-runtime:2.8.5")
    implementation("androidx.room:room-ktx:2.8.5")
    // FCM 离线推送：BoM 固定版本（35.2.0，Google Maven 发布于 2026-11-11）。
    implementation(platform("com.google.firebase:firebase-bom:35.2.0"))
    implementation("com.google.firebase:firebase-messaging")
    ksp("androidx.room:room-compiler:2.8.5")
    // 若存在受检本地 AAR 则按 vendor/inventory.json 绑定；当前语音转文字改由源码编译的 libtinyasr_jni.so 提供。
    if (nativeAars.isNotEmpty()) {
        implementation(files(nativeAars.map { it.second }))
    }
    // e2ee-core C ABI 绑定（保持共享核心纯 C 契约，不引入 JNI 符号）。
    implementation("net.java.dev.jna:jna:5.19.1@aar")
    testImplementation("net.java.dev.jna:jna:5.19.1@jar")

    testImplementation("junit:junit:4.13.2")
    testImplementation("org.jetbrains.kotlinx:kotlinx-coroutines-test:1.11.0")
    testImplementation("androidx.arch.core:core-testing:2.2.0")

    androidTestImplementation("androidx.test.ext:junit:1.3.0")
    androidTestImplementation("androidx.test:runner:1.7.0")
    androidTestImplementation("androidx.test:core-ktx:1.7.0")
    androidTestImplementation("androidx.test.espresso:espresso-core:3.7.0")
    androidTestImplementation("androidx.test.espresso:espresso-intents:3.7.0")
    androidTestImplementation("androidx.room:room-testing:2.8.5")
    androidTestImplementation("org.jetbrains.kotlinx:kotlinx-coroutines-test:1.11.0")
    androidTestImplementation("androidx.compose.ui:ui-test-junit4")
    debugImplementation("androidx.compose.ui:ui-tooling")
    debugImplementation("androidx.compose.ui:ui-test-manifest")
}

// 012 T006：单测按多个 JVM 并行执行（每个 fork 独立进程，静态单例不跨 fork 共享）；
// 默认 CPU 核数的一半且不超过 4（18 核本机实测 4 个 fork 最快，9 个 fork 因 JVM 启动与类初始化重复反而变慢），
// -Predcode.unitTestForks=<n> 覆盖，1 即串行对照。
val unitTestForks =
    providers.gradleProperty("redcode.unitTestForks").orNull?.toInt()
        ?: (Runtime.getRuntime().availableProcessors() / 2).coerceIn(1, 4)
require(unitTestForks >= 1) { "redcode.unitTestForks must be >= 1" }

tasks.withType<Test>().configureEach {
    maxParallelForks = unitTestForks
    if (coverageRequested) finalizedBy("jacocoDebugUnitTestReport")
}

// AGP 9 内置 Kotlin 的 debug 类输出在 intermediates/built_in_kotlinc/debug/compileDebugKotlin/classes
// （原 tmp/kotlin-classes/debug 已不存在，会得到空报告且门槛校验空过）。
tasks.register<JacocoReport>("jacocoDebugUnitTestReport") {
    dependsOn("testDebugUnitTest")

    reports {
        xml.required.set(true)
        html.required.set(true)
        csv.required.set(false)
    }

    val fileFilter =
        listOf(
            "**/R.class",
            "**/R$*.class",
            "**/BuildConfig.*",
            "**/Manifest*.*",
            "**/*Test*.*",
            "**/*ComposableSingletons*.*",
            "**/MainActivity*.*",
            "**/MainTab*.*",
            "**/RedCodeAppKt*.*",
            "**/*${'$'}DefaultImpls*.*",
            "**/*UiState*.*",
            "**/*FormState*.*",
            "**/*Request*.*",
            "**/*Response*.*",
            "**/data/auth/BackendAuth*.*",
            "**/data/chat/BackendChat*.*",
            "**/data/contacts/BackendFriend*.*",
            "**/data/contacts/BackendUser*.*",
            "**/data/auth/AndroidKeystoreKeyValueStore*.*",
            "**/data/preferences/DataStoreUserPreferenceStore*.*",
            "**/network/APIClient*.*",
            "**/JavaNetHttpTransport*.*",
            "**/HttpTransport*.*",
            "**/realtime/OkHttpWebSocketConnector*.*",
            "**/realtime/WebSocketTransport*.*",
            "**/*Dao*.*",
            "**/*_Impl*.*",
            "**/RedCodeDatabase*.*",
            "**/persistence/*Entity*.*",
            "**/core/model/**",
            "**/di/**",
            "**/ui/theme/**",
        )
    val debugTree =
        fileTree("${layout.buildDirectory.get()}/intermediates/built_in_kotlinc/debug/compileDebugKotlin/classes") {
            exclude(fileFilter)
        }
    val mainSrc = "${project.projectDir}/src/main/java"
    sourceDirectories.setFrom(files(mainSrc))
    classDirectories.setFrom(files(debugTree))
    executionData.setFrom(
        fileTree(layout.buildDirectory) {
            include(
                "jacoco/testDebugUnitTest.exec",
                "outputs/unit_test_code_coverage/debugUnitTest/testDebugUnitTest.exec",
            )
        },
    )
}

tasks.register<JacocoCoverageVerification>("jacocoDebugUnitTestVerification") {
    dependsOn("jacocoDebugUnitTestReport")

    val fileFilter =
        listOf(
            "**/R.class",
            "**/R$*.class",
            "**/BuildConfig.*",
            "**/Manifest*.*",
            "**/*Test*.*",
            "**/*ComposableSingletons*.*",
            "**/MainActivity*.*",
            "**/MainTab*.*",
            "**/RedCodeAppKt*.*",
            "**/*${'$'}DefaultImpls*.*",
            "**/*UiState*.*",
            "**/*FormState*.*",
            "**/*Request*.*",
            "**/*Response*.*",
            "**/data/auth/BackendAuth*.*",
            "**/data/chat/BackendChat*.*",
            "**/data/contacts/BackendFriend*.*",
            "**/data/contacts/BackendUser*.*",
            "**/data/auth/AndroidKeystoreKeyValueStore*.*",
            "**/data/preferences/DataStoreUserPreferenceStore*.*",
            "**/network/APIClient*.*",
            "**/JavaNetHttpTransport*.*",
            "**/HttpTransport*.*",
            "**/realtime/OkHttpWebSocketConnector*.*",
            "**/realtime/WebSocketTransport*.*",
            "**/*Dao*.*",
            "**/*_Impl*.*",
            "**/RedCodeDatabase*.*",
            "**/persistence/*Entity*.*",
            "**/core/model/**",
            "**/di/**",
            "**/ui/theme/**",
        )
    val debugTree =
        fileTree("${layout.buildDirectory.get()}/intermediates/built_in_kotlinc/debug/compileDebugKotlin/classes") {
            exclude(fileFilter)
        }
    sourceDirectories.setFrom(files("${project.projectDir}/src/main/java"))
    classDirectories.setFrom(files(debugTree))
    executionData.setFrom(
        fileTree(layout.buildDirectory) {
            include(
                "jacoco/testDebugUnitTest.exec",
                "outputs/unit_test_code_coverage/debugUnitTest/testDebugUnitTest.exec",
            )
        },
    )
    violationRules {
        rule {
            element = "BUNDLE"
            limit {
                counter = "INSTRUCTION"
                value = "COVEREDRATIO"
                minimum = "0.30".toBigDecimal()
            }
            limit {
                counter = "BRANCH"
                value = "COVEREDRATIO"
                minimum = "0.15".toBigDecimal()
            }
            limit {
                counter = "LINE"
                value = "COVEREDRATIO"
                minimum = "0.40".toBigDecimal()
            }
        }
    }
}

tasks.register("coverageDebugUnitTest") {
    dependsOn("jacocoDebugUnitTestVerification")
}
