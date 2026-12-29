package com.redcode.im.androidapp.core.logging

import java.io.File
import java.time.LocalDate
import java.time.ZoneId
import java.time.ZonedDateTime
import java.util.zip.ZipFile
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/** 文件日志：按天文件、单日轮转、保留天数与总量、溢出计数，以及导出按天数筛选与 zip 内容。 */
class FileLogSinkTest {
    private val zone = ZoneId.of("Asia/Shanghai")
    private lateinit var dir: File
    private var now = millis(2026, 11, 23, 10, 0)

    @Before
    fun setUp() {
        // 不用系统临时目录：放在模块 build/ 下，测试结束删除。
        dir = File("build/test-scratch/file-log-sink-${System.nanoTime()}").absoluteFile
        dir.mkdirs()
    }

    @After
    fun tearDown() {
        dir.deleteRecursively()
        AppLog.install(null)
    }

    private fun millis(y: Int, m: Int, d: Int, h: Int, min: Int) = ZonedDateTime.of(y, m, d, h, min, 0, 0, zone).toInstant().toEpochMilli()

    private fun sink(
        maxFileBytes: Long = 10L * 1024 * 1024,
        maxTotalBytes: Long = 200L * 1024 * 1024,
        maxBufferedLines: Int = 20_000,
    ) = FileLogSink(
        directory = dir,
        clock = { now },
        zone = { zone },
        maxFileBytes = maxFileBytes,
        maxTotalBytes = maxTotalBytes,
        flushIntervalMillis = 60_000,
        flushThreshold = 1_000_000,
        maxBufferedLines = maxBufferedLines,
    )

    private fun record(message: String, at: Long = now, tag: String = "realtime") = LogRecord(at, LogLevel.Info, tag, message)

    @Test
    fun write_isBufferedThenAppendedToDailyFile() {
        val sink = sink()
        sink.write(record("state Connecting -> Connected"))
        assertFalse(File(dir, "chatly-2026-11-23.log").exists())
        sink.drainNow()
        // 跨天：同一批里写到两个文件。
        sink.write(record("late", millis(2026, 11, 23, 23, 59)))
        sink.write(record("early", millis(2026, 11, 24, 0, 1)))
        sink.drainNow()
        val today = File(dir, "chatly-2026-11-23.log").readText()
        assertEquals(
            "2026-11-23T10:00:00.000+08:00 INFO  [realtime] state Connecting -> Connected\n" +
                "2026-11-23T23:59:00.000+08:00 INFO  [realtime] late\n",
            today,
        )
        assertEquals("2026-11-24T00:01:00.000+08:00 INFO  [realtime] early\n", File(dir, "chatly-2026-11-24.log").readText())
        sink.close()
    }

    @Test
    fun dailyFile_rotatesWhenOverLimit_keepingOnlyOneOldPart() {
        val sink = sink(maxFileBytes = 200)
        repeat(3) { round ->
            repeat(3) { sink.write(record("round=$round line=$it ${"x".repeat(20)}")) }
            sink.drainNow()
        }
        val names = listLogFiles(dir).map { it.name }
        assertEquals(listOf("chatly-2026-11-23.1.log", "chatly-2026-11-23.log"), names)
        val main = File(dir, "chatly-2026-11-23.log").readText()
        val old = File(dir, "chatly-2026-11-23.1.log").readText()
        // 每轮一批约 250 字节 > 200：每轮都先把主文件轮转成 .1（覆盖上一段），所以主文件只有最新一轮、.1 只有上一轮。
        assertTrue(main.contains("round=2") && !main.contains("round=1"))
        assertTrue(old.contains("round=1") && !old.contains("round=0"))
        sink.close()
    }

    @Test
    fun cleanup_dropsFilesOlderThanRetentionAndEnforcesTotal() {
        fun put(day: LocalDate, bytes: Int, part: String = "") = File(dir, "chatly-$day$part.log").writeText("x".repeat(bytes))
        val today = LocalDate.of(2026, 11, 23)
        put(today.minusDays(30), 10) // 第 31 天：过期
        put(today.minusDays(29), 10) // 第 30 天：保留
        put(today.minusDays(3), 400)
        put(today.minusDays(2), 400)
        put(today, 400, ".1")
        put(today, 400)
        File(dir, "notes.txt").writeText("not a log")
        sink(maxTotalBytes = 900).cleanup()
        val names = listLogFiles(dir).map { it.name }
        // 30 天外删除；总量 1610 > 900：从最旧删起（29 天前、3 天前、2 天前），当天主文件与 .1 剩 800。
        assertEquals(listOf("chatly-2026-11-23.1.log", "chatly-2026-11-23.log"), names)
        assertTrue(File(dir, "notes.txt").exists())
    }

    @Test
    fun cleanup_neverDeletesTodaysMainFile() {
        File(dir, "chatly-2026-11-23.log").writeText("x".repeat(1000))
        sink(maxTotalBytes = 10).cleanup()
        assertTrue(File(dir, "chatly-2026-11-23.log").exists())
    }

    @Test
    fun bufferOverflow_dropsOldestAndReportsCount() {
        val sink = sink(maxBufferedLines = 2)
        sink.write(record("a"))
        sink.write(record("b"))
        sink.write(record("c"))
        sink.drainNow()
        val lines = File(dir, "chatly-2026-11-23.log").readLines()
        assertEquals(3, lines.size)
        assertTrue(lines[0].endsWith("[realtime] b"))
        assertTrue(lines[1].endsWith("[realtime] c"))
        assertTrue(lines[2], lines[2].contains("WARN  [log] dropped 1 log lines"))
        sink.close()
    }

    @Test
    fun flushBlocking_writesThroughBackgroundExecutor() {
        val sink = sink()
        AppLog.install(sink, clock = { now })
        AppLog.i("app", "launch version=4.0.0 build=402")
        AppLog.flushBlocking(2_000)
        assertTrue(File(dir, "chatly-2026-11-23.log").readText().contains("INFO  [app] launch version=4.0.0 build=402"))
        sink.close()
    }

    @Test
    fun exporter_selectsRequestedDaysAndWritesZip() {
        val today = LocalDate.of(2026, 11, 23)
        listOf(0L, 1L, 6L, 7L, 29L).forEach { File(dir, "chatly-${today.minusDays(it)}.log").writeText("day-$it\n") }
        File(dir, "chatly-$today.1.log").writeText("older part\n")
        val exporter = LogExporter(dir, clock = { now }, zone = { zone })

        assertEquals(listOf("chatly-2026-11-23.1.log", "chatly-2026-11-23.log"), exporter.select(1).files.map { it.name })
        val week = exporter.select(LOG_EXPORT_DEFAULT_DAYS)
        assertEquals(LocalDate.of(2026, 11, 17), week.firstDay)
        assertEquals(listOf("chatly-2026-11-17.log", "chatly-2026-11-22.log", "chatly-2026-11-23.1.log", "chatly-2026-11-23.log"), week.files.map { it.name })
        // 越界夹到 1–30。
        assertEquals(6, exporter.select(99).files.size)
        assertEquals(2, exporter.select(0).files.size)

        val info =
            LogExportInfo(
                appVersion = "4.0.0",
                buildNumber = 402,
                edition = "normal",
                operatingSystemVersion = "Android 14 (SDK 34)",
                locale = "es-MX",
                apiHost = "redcode-im-api.imchatly.com",
                distribution = "direct",
                deviceManufacturer = "Google",
                deviceModel = "sdk_gphone64_arm64",
                sdkInt = 34,
            )
        val name = LogExporter.suggestedFileName("4.0.0", 402, now, zone)
        assertEquals("Chatly-logs-4.0.0-402-20261123-1000.zip", name)
        val target = File(dir, "out/$name")
        val selection = exporter.exportZip(7, info, target, listOf("notification_state: post_notifications=granted"))
        assertEquals(4, selection.files.size)
        ZipFile(target).use { zip ->
            val entries = zip.entries().toList().map { it.name }
            assertEquals(
                listOf("summary.txt", "logs/chatly-2026-11-17.log", "logs/chatly-2026-11-22.log", "logs/chatly-2026-11-23.1.log", "logs/chatly-2026-11-23.log"),
                entries,
            )
            val summary = zip.getInputStream(zip.getEntry("summary.txt")).readBytes().toString(Charsets.UTF_8)
            listOf(
                "Chatly android diagnostic logs",
                "app_version: 4.0.0",
                "build_number: 402",
                "edition: normal",
                "os: android",
                "os_version: Android 14 (SDK 34)",
                "locale: es-MX",
                "exported_at: 2026-11-23T10:00:00.000+08:00",
                "requested_days: 7",
                "date_range: 2026-11-17 ~ 2026-11-23",
                "api_host: redcode-im-api.imchatly.com",
                "device_manufacturer: Google",
                "device_model: sdk_gphone64_arm64",
                "sdk_int: 34",
                "notification_state: post_notifications=granted",
                "files: 4",
                "privacy: ",
            ).forEach { assertTrue("summary 缺少 $it:\n$summary", summary.contains(it)) }
            assertEquals("day-0\n", zip.getInputStream(zip.getEntry("logs/chatly-2026-11-23.log")).readBytes().toString(Charsets.UTF_8))
        }
        assertFalse(File(dir, "out/$name.part").exists())
    }
}
