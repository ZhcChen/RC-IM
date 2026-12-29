package com.redcode.im.androidapp.crash

import java.io.File
import kotlinx.serialization.decodeFromString
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class CrashReporterTest {
    @get:Rule
    val temporaryFolder = TemporaryFolder()

    // install() 会替换 JVM 全局默认未捕获异常处理器；不恢复的话，同一测试 JVM 里后续用例线程的
    // 未捕获异常会被路由到本用例已删除的临时目录（并行/串行下覆盖率与行为随执行顺序变化）。
    private val originalDefaultHandler = Thread.getDefaultUncaughtExceptionHandler()

    @After
    fun restoreDefaultUncaughtExceptionHandler() {
        Thread.setDefaultUncaughtExceptionHandler(originalDefaultHandler)
    }

    private fun newReporter(
        pendingDir: File,
        crashLog: CrashLog = CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { _, _ -> }),
        appVersion: String = "2.0.15 (16)",
        deviceModel: String = "Xiaomi Mi MIX 2S",
        androidSdk: Int = 33,
    ): CrashReporter =
        CrashReporter(
            crashPendingDirectory = pendingDir,
            crashLog = crashLog,
            appVersion = appVersion,
            deviceModel = deviceModel,
            androidSdk = androidSdk,
        )

    @Test
    fun buildCrashRecord_serializesAllFieldsIncludingAppVersionFormat() {
        val crashLog = CrashLog(buffer = InMemoryLogBuffer(), logcatWriter = { _, _ -> })
        crashLog.append("Net", "HTTP GET /x 失败")
        crashLog.setActivePage("chat:room-1")
        crashLog.setActiveMediaKey("messages/r1/att-42")
        val reporter = newReporter(temporaryFolder.newFolder("pending"), crashLog)
        val throwable = RuntimeException("boom")

        val record = reporter.buildCrashRecord(Thread.currentThread(), throwable)

        assertEquals("2.0.15 (16)", record.app_version)
        assertEquals("Xiaomi Mi MIX 2S", record.device_model)
        assertEquals(33, record.android_sdk)
        assertEquals(throwable.javaClass.name, record.exception_class)
        assertEquals("boom", record.exception_message)
        assertEquals(throwable.stackTraceToString(), record.stack)
        assertEquals("[Net] HTTP GET /x 失败", record.log_lines)
        assertEquals("chat:room-1", record.current_page)
        assertEquals("messages/r1/att-42", record.media_message_key)
        assertNotNull(record.occurred_at)
        assertTrue("occurred_at 应为 ISO-8601 UTC: ${record.occurred_at}", record.occurred_at!!.contains("T"))

        val json = CrashReportJson.json.encodeToString(record)
        val expectedKeys =
            listOf(
                "occurred_at",
                "app_version",
                "device_model",
                "android_sdk",
                "thread_name",
                "exception_class",
                "exception_message",
                "stack",
                "log_lines",
                "current_page",
                "media_message_key",
            )
        expectedKeys.forEach { key ->
            assertTrue("JSON 缺少字段 $key: $json", json.contains("\"$key\""))
        }
        assertTrue(json.contains("2.0.15 (16)"))
        assertTrue(json.contains("messages/r1/att-42"))
    }

    @Test
    fun stackOver64KB_truncatedToLimit() {
        val reporter = newReporter(temporaryFolder.newFolder("pending"))
        val throwable = RuntimeException("big")
        throwable.stackTrace =
            Array(6000) { index ->
                StackTraceElement("com.example.Cls$index", "method$index", "File.kt", index)
            }
        val full = throwable.stackTraceToString()
        assertTrue(
            "前置条件：完整堆栈应 > 64KB，实际 ${full.toByteArray(Charsets.UTF_8).size}",
            full.toByteArray(Charsets.UTF_8).size > CrashReporter.MAX_STACK_BYTES,
        )

        val record = reporter.buildCrashRecord(Thread.currentThread(), throwable)

        assertTrue(
            "截断后堆栈 ${record.stack.toByteArray(Charsets.UTF_8).size} 应 ≤ 64KB",
            record.stack.toByteArray(Charsets.UTF_8).size <= CrashReporter.MAX_STACK_BYTES,
        )
        assertTrue("截断应保留头部（崩溃点）", full.startsWith(record.stack))
        assertTrue("截断应缩短堆栈", record.stack.length < full.length)
    }

    @Test
    fun logLines_nearCapBuffer_joinedOver64KB_truncatedToLimit() {
        // 200 行 × 327 字节 = 65400 ≤ 64KB（缓冲单行字节总上限），全部保留；
        // joinToString("\n") 追加 199 个分隔符字节后 = 65599 > 65536，必然触发拼接后截断
        val buffer = InMemoryLogBuffer()
        repeat(200) { buffer.append("a".repeat(327)) }
        val log = CrashLog(buffer = buffer, logcatWriter = { _, _ -> })
        val reporter = newReporter(temporaryFolder.newFolder("pending"), log)

        val record = reporter.buildCrashRecord(Thread.currentThread(), RuntimeException("x"))

        val joined = buffer.snapshot().joinToString("\n")
        assertTrue(
            "前置条件：joinToString 后应 > 64KB，实际 ${joined.toByteArray(Charsets.UTF_8).size}",
            joined.toByteArray(Charsets.UTF_8).size > CrashReporter.MAX_LOG_LINES_BYTES,
        )
        val logLines = record.log_lines!!
        val bytes = logLines.toByteArray(Charsets.UTF_8).size
        assertTrue("截断后 log_lines 字节 $bytes 应 ≤ 64KB", bytes <= CrashReporter.MAX_LOG_LINES_BYTES)
        assertTrue("截断应保留头部", joined.startsWith(logLines))
        // 记录仍可完整序列化（服务端可接受）
        CrashReportJson.json.encodeToString(record)
    }

    @Test
    fun exceptionMessageOver16KB_truncatedToLimit() {
        val reporter = newReporter(temporaryFolder.newFolder("pending"))
        val message = "m".repeat(20 * 1024)
        assertTrue(
            "前置条件：异常消息应 > 16KB，实际 ${message.toByteArray(Charsets.UTF_8).size}",
            message.toByteArray(Charsets.UTF_8).size > CrashReporter.MAX_EXCEPTION_MESSAGE_BYTES,
        )

        val record = reporter.buildCrashRecord(Thread.currentThread(), RuntimeException(message))

        val truncated = record.exception_message!!
        assertTrue(
            "截断后 exception_message 字节 ${truncated.toByteArray(Charsets.UTF_8).size} 应 ≤ 16KB",
            truncated.toByteArray(Charsets.UTF_8).size <= CrashReporter.MAX_EXCEPTION_MESSAGE_BYTES,
        )
        assertTrue("截断应保留头部", truncated.startsWith("m"))
        assertTrue("截断应缩短消息", truncated.length < message.length)
    }

    @Test
    fun jsonContract_fullRecord_matchesRustFieldNamesExactly() {
        // 与 api/tests/client_crash_report_integration.rs 的 fixture 字段一一对应（F14-Kotlin）
        val record =
            CrashRecord(
                occurred_at = "2026-08-17T10:00:00Z",
                app_version = "2.0.16 (17)",
                device_model = "Xiaomi MIX 2S",
                android_sdk = 33,
                thread_name = "main",
                exception_class = "java.lang.NullPointerException",
                exception_message = "Null key",
                stack = "java.lang.NullPointerException: Null key\n\tat com.redcode.im.MainActivity.onCreate(MainActivity.kt:42)",
                log_lines = "line1\nline2",
                current_page = "chat",
                media_message_key = "msg_123",
            )

        val json = CrashReportJson.json.encodeToString(record)
        val keys = Json.parseToJsonElement(json).jsonObject.keys

        assertEquals(
            setOf(
                "occurred_at",
                "app_version",
                "device_model",
                "android_sdk",
                "thread_name",
                "exception_class",
                "exception_message",
                "stack",
                "log_lines",
                "current_page",
                "media_message_key",
            ),
            keys,
        )
    }

    @Test
    fun jsonContract_sparseRecord_omitsNullOptionals() {
        // 稀疏记录：仅必填字段上送，null 可选字段（encodeDefaults=false）不进 JSON
        val record =
            CrashRecord(
                app_version = "2.0.16 (17)",
                exception_class = "java.lang.RuntimeException",
                stack = "at X",
            )

        val json = CrashReportJson.json.encodeToString(record)
        val keys = Json.parseToJsonElement(json).jsonObject.keys

        assertEquals(setOf("app_version", "exception_class", "stack"), keys)
    }

    @Test
    fun writePendingFile_createsExpectedFileNameAtomically() {
        val pendingDir = temporaryFolder.newFolder("pending")
        val reporter = newReporter(pendingDir)
        val record = reporter.buildCrashRecord(Thread.currentThread(), RuntimeException("x"))

        val file = reporter.writePendingFile(record)

        assertTrue(file.isFile)
        assertTrue(
            "文件名应符合 yyyyMMdd-HHmmss-SSS-<random>.json: ${file.name}",
            file.name.matches(Regex("""\d{8}-\d{6}-\d{3}-[0-9a-f]{8}\.json""")),
        )
        assertEquals(1, pendingDir.listFiles().orEmpty().size)
        assertTrue("不应残留 .tmp 文件", pendingDir.listFiles().orEmpty().none { it.name.endsWith(".tmp") })

        val parsed = CrashReportJson.json.decodeFromString<CrashRecord>(file.readText(Charsets.UTF_8))
        assertEquals(record.app_version, parsed.app_version)
        assertEquals(record.stack, parsed.stack)
    }

    @Test
    fun writeFailure_degradesSilently_andStillInvokesPreviousHandler() {
        // crash-pending 路径是一个普通文件：mkdirs 必然失败 -> 写盘抛 IOException，必须静默降级
        val blocked = temporaryFolder.newFile("crash-pending")
        val reporter = newReporter(blocked)

        val invoked = mutableListOf<Throwable>()
        val previous = Thread.UncaughtExceptionHandler { _, throwable -> invoked += throwable }
        reporter.install(previousHandler = previous)

        val crash = RuntimeException("crash")
        // 不抛异常（静默降级），且旧 handler 仍被调用
        reporter.handler.uncaughtException(Thread.currentThread(), crash)

        assertEquals(listOf(crash), invoked)
    }

    @Test
    fun install_chainsToPreviousHandlerOnCrash() {
        val pendingDir = temporaryFolder.newFolder("pending")
        val reporter = newReporter(pendingDir)

        val invoked = mutableListOf<Throwable>()
        val previous = Thread.UncaughtExceptionHandler { _, throwable -> invoked += throwable }
        reporter.install(previousHandler = previous)

        val crash = RuntimeException("crash")
        reporter.handler.uncaughtException(Thread.currentThread(), crash)

        assertEquals(listOf(crash), invoked)
        // 崩溃记录已落盘
        assertEquals(1, pendingDir.listFiles().orEmpty().size)
    }
}
