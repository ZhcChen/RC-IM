import Foundation
import XCTest
@testable import RedCodeCore

/// 011 T041：本地诊断日志（格式与桌面端一致、轮转/保留、导出筛选与 zip、脱敏）。
final class DiagnosticLogTests: XCTestCase {
    private let shanghai = TimeZone(identifier: "Asia/Shanghai")!
    private var directory: URL!

    override func setUpWithError() throws {
        directory = FileManager.default.temporaryDirectory
            .appendingPathComponent("redcode-log-tests-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
    }

    override func tearDownWithError() throws {
        AppLog.install(nil)
        try? FileManager.default.removeItem(at: directory)
    }

    private func date(_ iso: String) -> Date {
        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return formatter.date(from: iso)!
    }

    // MARK: - 格式

    func testLineFormatMatchesDesktop() {
        let record = LogRecord(time: date("2026-11-23T10:21:16.340+08:00"), level: .info, tag: "badge", message: "set count=1 label=1")
        XCTAssertEqual(LogFormat.line(record, timeZone: shanghai), "2026-11-23T10:21:16.340+08:00 INFO  [badge] set count=1 label=1")
        let warn = LogRecord(time: date("2026-11-23T10:20:56.754+08:00"), level: .warn, tag: "realtime", message: "a\r\nb\nc")
        XCTAssertEqual(
            LogFormat.line(warn, timeZone: shanghai),
            "2026-11-23T10:20:56.754+08:00 WARN  [realtime] a\n  b\n  c"
        )
        let error = LogRecord(time: date("2026-11-23T10:20:56.007+08:00"), level: .error, tag: "crash", message: "x")
        XCTAssertTrue(LogFormat.line(error, timeZone: shanghai).hasPrefix("2026-11-23T10:20:56.007+08:00 ERROR [crash] "))
    }

    func testTimestampUsesLocalOffsetIncludingNegative() {
        let ny = TimeZone(identifier: "America/New_York")!
        XCTAssertEqual(LogFormat.timestamp(date("2026-11-23T02:00:00.005Z"), timeZone: ny), "2026-11-22T21:00:00.005-05:00")
        XCTAssertEqual(LogFormat.timestamp(date("2026-11-23T02:00:00.999Z"), timeZone: TimeZone(secondsFromGMT: 0)!), "2026-11-23T02:00:00.999+00:00")
        let kolkata = TimeZone(identifier: "Asia/Kolkata")!
        XCTAssertEqual(LogFormat.timestamp(date("2026-11-23T00:00:00.000Z"), timeZone: kolkata), "2026-11-23T05:30:00.000+05:30")
    }

    func testFileNamesAndParsing() {
        XCTAssertEqual(LogFiles.fileName(for: date("2026-11-22T16:30:00.000Z"), timeZone: shanghai), "chatly-2026-11-23.log")
        XCTAssertEqual(LogFiles.parse("chatly-2026-11-23.log")?.day, "2026-11-23")
        XCTAssertEqual(LogFiles.parse("chatly-2026-11-23.1.log")?.part, 1)
        XCTAssertNil(LogFiles.parse("chatly-2026-11-23.txt"))
        XCTAssertNil(LogFiles.parse("other-2026-11-23.log"))
        XCTAssertEqual(LogFiles.day(date("2026-03-01T04:00:00.000Z"), offset: -1, timeZone: shanghai), "2026-02-28")
    }

    // MARK: - 写入、轮转与保留

    func testSinkWritesBatchedLinesToDailyFile() async throws {
        let clock = date("2026-11-23T10:00:00.000+08:00")
        let sink = try FileLogSink.open(directory: directory, clock: { clock }, timeZone: shanghai)
        sink.write(LogRecord(time: clock, level: .info, tag: "app", message: "start"))
        sink.write(LogRecord(time: clock.addingTimeInterval(1), level: .warn, tag: "http", message: "failed"))
        // 跨天：写进第二天的文件。
        sink.write(LogRecord(time: date("2026-11-24T00:00:01.000+08:00"), level: .info, tag: "app", message: "next day"))
        await sink.flush()
        let today = try String(contentsOf: directory.appendingPathComponent("chatly-2026-11-23.log"), encoding: .utf8)
        XCTAssertEqual(today, """
        2026-11-23T10:00:00.000+08:00 INFO  [app] start
        2026-11-23T10:00:01.000+08:00 WARN  [http] failed

        """)
        XCTAssertTrue(FileManager.default.fileExists(atPath: directory.appendingPathComponent("chatly-2026-11-24.log").path))
        let excluded = try directory.resourceValues(forKeys: [.isExcludedFromBackupKey]).isExcludedFromBackup
        XCTAssertEqual(excluded, true)
    }

    func testSinkRotatesWhenDailyFileExceedsLimit() throws {
        let clock = date("2026-11-23T10:00:00.000+08:00")
        let sink = try FileLogSink.open(directory: directory, clock: { clock }, timeZone: shanghai, maxFileBytes: 200)
        let filler = String(repeating: "x", count: 120)
        for index in 0..<3 {
            sink.write(LogRecord(time: clock, level: .info, tag: "app", message: "\(index) \(filler)"))
            sink.flushSync()
        }
        let files = LogFiles.list(in: directory).map(\.name)
        XCTAssertEqual(files, ["chatly-2026-11-23.1.log", "chatly-2026-11-23.log"])
        let main = try String(contentsOf: directory.appendingPathComponent("chatly-2026-11-23.log"), encoding: .utf8)
        XCTAssertTrue(main.contains("[app] 2 "))
        let rotated = try String(contentsOf: directory.appendingPathComponent("chatly-2026-11-23.1.log"), encoding: .utf8)
        XCTAssertTrue(rotated.contains("[app] 1 "), "旧段被最近一次轮转覆盖")
        XCTAssertFalse(rotated.contains("[app] 0 "))
    }

    func testCleanupKeepsThirtyDaysAndTotalLimit() throws {
        let names = ["chatly-2026-10-24.log", "chatly-2026-10-25.log", "chatly-2026-11-20.log", "chatly-2026-11-23.log", "notes.txt"]
        for name in names {
            try Data(repeating: 65, count: 100).write(to: directory.appendingPathComponent(name))
        }
        let clock = date("2026-11-23T09:00:00.000+08:00")
        _ = try FileLogSink.open(directory: directory, clock: { clock }, timeZone: shanghai)
        // 保留 30 天：2026-10-25 ~ 2026-11-23；无关文件不动。
        XCTAssertEqual(LogFiles.list(in: directory).map(\.name), ["chatly-2026-10-25.log", "chatly-2026-11-20.log", "chatly-2026-11-23.log"])
        XCTAssertTrue(FileManager.default.fileExists(atPath: directory.appendingPathComponent("notes.txt").path))

        // 总量上限：从最旧的删起，当天主文件不删。
        _ = try FileLogSink.open(directory: directory, clock: { clock }, timeZone: shanghai, maxTotalBytes: 150)
        XCTAssertEqual(LogFiles.list(in: directory).map(\.name), ["chatly-2026-11-23.log"])
    }

    func testBufferOverflowRecordsDroppedCount() async throws {
        let clock = date("2026-11-23T10:00:00.000+08:00")
        let sink = FileLogSink(directory: directory, clock: { clock }, timeZone: shanghai, flushInterval: 60, flushThreshold: 1000, maxBufferedLines: 2)
        for index in 0..<5 {
            sink.write(LogRecord(time: clock, level: .info, tag: "app", message: "line \(index)"))
        }
        await sink.flush()
        let text = try String(contentsOf: directory.appendingPathComponent("chatly-2026-11-23.log"), encoding: .utf8)
        XCTAssertFalse(text.contains("line 0"))
        XCTAssertTrue(text.contains("line 3") && text.contains("line 4"))
        XCTAssertTrue(text.contains("WARN  [log] dropped 3 log lines"))
    }

    func testAppLogIsNoOpWithoutSinkAndRedactsWithSink() {
        AppLog.install(nil)
        AppLog.info("app", "nothing")
        let memory = MemoryLogSink()
        let fixed = date("2026-11-23T10:00:00.000+08:00")
        AppLog.install(memory, clock: { fixed })
        AppLog.debug("app", "debug dropped")
        AppLog.warn("http", "token=abc.def password=hunter2 user@example.com", error: CocoaError(.fileNoSuchFile))
        XCTAssertEqual(memory.records.count, 1)
        let message = memory.records[0].message
        XCTAssertTrue(message.hasPrefix("token=<redacted> password=<redacted> <email> error="), message)
        XCTAssertFalse(message.contains("hunter2"))
    }

    // MARK: - 脱敏

    func testRedactorCoversDesktopRules() {
        let cases: [(String, String)] = [
            ("GET https://cdn.example.com/rooms/1f0e8a12-1234-4abc-9def-0123456789ab/files/abc123def456ghi789jk?sign=xyz&q-signature=1#frag",
             "GET https://cdn.example.com/rooms/:id/files/:id?…"),
            ("ws wss://api.example.com:8443/ws?token=eyJabc", "ws wss://api.example.com:8443/ws?…"),
            ("auth eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxMjM0NSJ9.c2lnbmF0dXJl done", "auth <jwt> done"),
            ("Authorization: Bearer abc.DEF-123", "Authorization: <redacted> <redacted>"),
            ("header Bearer abc.DEF-123 end", "header Bearer <redacted> end"),
            (#"{"password":"p@ss","code":"123456","sms_code":991122}"#, #"{"password":<redacted>,"code":<redacted>,"sms_code":<redacted>}"#),
            ("refresh_token=r1&x=2", "refresh_token=<redacted>&x=2"),
            ("mail a.b+c@mail.example.org now", "mail <email> now"),
            ("phone 13812345678 / +86 13912345678 / +14155550123", "phone <phone> / <phone> / <phone>"),
        ]
        for (input, expected) in cases {
            XCTAssertEqual(LogRedactor.redact(input), expected, input)
        }
    }

    /// 019 T044（T040 复核样例）：带前缀的令牌键、二维码令牌、拉美 10 位与分组手机号。
    func testRedactorCoversT040ReviewSamples() {
        let cases: [(String, String)] = [
            ("scan qr_token=AbCdEfGhIjKlMnOpQrStUv ok", "scan qr_token=<redacted> ok"),
            ("push fcm_token=xyz123 registered", "push fcm_token=<redacted> registered"),
            ("pushToken=abcDEF ready", "pushToken=<redacted> ready"),
            (#"{"apnsDeviceToken":"a1b2","qrToken":"z9"}"#, #"{"apnsDeviceToken":<redacted>,"qrToken":<redacted>}"#),
            ("deviceToken: 0f0f0f", "deviceToken: <redacted>"),
            ("accessToken=abc", "accessToken=<redacted>"),
            ("qr=redcode-im://u/AbCdEfGhIjKlMnOpQrStUv end", "qr=redcode-im://u/<redacted> end"),
            ("open https://www.imchatly.com/u/AbCdEfGh", "open https://www.imchatly.com/u/:token"),
            ("tel 5512345678 fin", "tel <phone> fin"),
            ("tel +52 55 1234 5678 fin", "tel <phone> fin"),
            ("tel 55-1234-5678 / 300 123 4567", "tel <phone> / <phone>"),
            ("cn 138 0013 8000 / 138-0013-8000", "cn <phone> / <phone>"),
            ("user:13800138000", "user:<phone>"),
        ]
        for (input, expected) in cases {
            XCTAssertEqual(LogRedactor.redact(input), expected, input)
        }
    }

    func testRedactorKeepsTimestampsSizesAndStatusCodes() {
        let input = "2026-11-27 10:00:00.123 ts=1732700000 epoch 1732700000 bytes=2147483648 status_code=500 close_code=1006 tokens=3 +1 23"
        XCTAssertEqual(LogRedactor.redact(input), input)
    }

    func testRedactorDoesNotTouchNumbersCodesAndIDs() {
        let input = "closed close_code=1006 ready_ms=152340 bytes=10485760 build=402 room=1f0e8a12-1234-4abc-9def-0123456789ab status=500"
        XCTAssertEqual(LogRedactor.redact(input), input)
    }

    func testRedactorTruncatesLongMessages() {
        let text = LogRedactor.redact(String(repeating: "a", count: LogRedactor.maxMessageLength + 10))
        XCTAssertTrue(text.hasSuffix("…(truncated)"))
        XCTAssertEqual(text.count, LogRedactor.maxMessageLength + "…(truncated)".count)
    }

    func testPathTemplate() {
        XCTAssertEqual(LogRedactor.pathTemplate("/rooms/1f0e8a12-1234-4abc-9def-0123456789ab/messages?before=1"), "/rooms/:id/messages")
        XCTAssertEqual(LogRedactor.pathTemplate("/users/12345/settings"), "/users/:id/settings")
        XCTAssertEqual(LogRedactor.pathTemplate("/notifications/preferences_for_everyone"), "/notifications/preferences_for_everyone")
    }

    // MARK: - 导出

    func testExportSelectsRecentDaysAndClamps() throws {
        for name in ["chatly-2026-11-15.log", "chatly-2026-11-16.log", "chatly-2026-11-22.1.log", "chatly-2026-11-22.log", "chatly-2026-11-23.log", "chatly-2026-11-24.log"] {
            try Data("x\n".utf8).write(to: directory.appendingPathComponent(name))
        }
        let now = date("2026-11-23T12:00:00.000+08:00")
        let exporter = LogExporter(directory: directory, clock: { now }, timeZone: shanghai)
        let week = exporter.select(days: 7)
        XCTAssertEqual(week.firstDay, "2026-11-17")
        XCTAssertEqual(week.lastDay, "2026-11-23")
        XCTAssertEqual(week.files.map(\.name), ["chatly-2026-11-22.1.log", "chatly-2026-11-22.log", "chatly-2026-11-23.log"])
        XCTAssertEqual(exporter.select(days: 0).files.map(\.name), ["chatly-2026-11-23.log"], "下限 1 天")
        XCTAssertEqual(exporter.select(days: 99).firstDay, "2026-10-25", "上限 30 天")
        XCTAssertEqual(LogExporter.clampDays(8), 8)
        XCTAssertEqual(LogExporter.defaultDays, 7)
    }

    func testSummaryTitleFollowsPlatform() {
        XCTAssertEqual(ClientPlatform.iOS.diagnosticLogTitle, "Chatly iOS diagnostic logs", "iOS 首行保持原文")
        XCTAssertEqual(ClientPlatform.macOS.diagnosticLogTitle, "Chatly macOS diagnostic logs")
        let info = LogExportInfo(
            appVersion: "1.0.0", buildNumber: "1", edition: "normal", distribution: "direct",
            operatingSystem: "macos", operatingSystemVersion: "27.0", deviceModel: "Mac", locale: "zh-Hans",
            appLanguage: nil, apiHost: nil, notificationSettings: nil
        )
        let now = date("2026-11-23T12:00:00.000+08:00")
        let mac = LogExporter(directory: directory, clock: { now }, timeZone: shanghai, platform: .macOS)
        let summary = mac.summary(info: info, selection: mac.select(days: 1), days: 1)
        XCTAssertEqual(summary.split(separator: "\n").first.map(String.init), "Chatly macOS diagnostic logs")
    }

    func testSuggestedFileName() {
        let name = LogExporter.suggestedFileName(version: "4.0.0", buildNumber: "402", now: date("2026-11-23T09:05:00.000+08:00"), timeZone: shanghai)
        XCTAssertEqual(name, "Chatly-logs-4.0.0-402-20261123-0905.zip")
        XCTAssertEqual(
            LogExporter.suggestedFileName(version: "4.0 beta/1", buildNumber: "4", now: date("2026-11-23T09:05:00.000+08:00"), timeZone: shanghai),
            "Chatly-logs-4.0_beta_1-4-20261123-0905.zip"
        )
    }

    func testExportZipContainsSummaryAndSelectedLogs() throws {
        let now = date("2026-11-23T12:00:00.000+08:00")
        let sink = try FileLogSink.open(directory: directory, clock: { now }, timeZone: shanghai)
        for index in 0..<500 {
            sink.write(LogRecord(time: now, level: .info, tag: "realtime", message: "event message room=r\(index) msg=m\(index) type=text"))
        }
        sink.flushSync()
        try Data("old\n".utf8).write(to: directory.appendingPathComponent("chatly-2026-11-01.log"))
        let info = LogExportInfo(
            appVersion: "4.0.0", buildNumber: "402", edition: "normal", distribution: "direct",
            operatingSystem: "ios", operatingSystemVersion: "27.2", deviceModel: "iPhone18,1", locale: "es-ES",
            appLanguage: "es", apiHost: "https://api.example.com", notificationSettings: "auth=authorized alert=enabled"
        )
        let exporter = LogExporter(directory: directory, clock: { now }, timeZone: shanghai, platform: .iOS)
        let out = directory.appendingPathComponent("out", isDirectory: true)
        try FileManager.default.createDirectory(at: out, withIntermediateDirectories: true)
        let zip = out.appendingPathComponent("logs.zip")
        let selection = try exporter.exportZip(days: 7, info: info, to: zip)
        XCTAssertEqual(selection.files.map(\.name), ["chatly-2026-11-23.log"])

        let entries = try ZipTestReader.read(zip)
        XCTAssertEqual(entries.map(\.name), ["summary.txt", "logs/chatly-2026-11-23.log"])
        let summary = String(decoding: entries[0].data, as: UTF8.self)
        for line in [
            "Chatly iOS diagnostic logs", "app_version: 4.0.0", "build_number: 402", "distribution: direct",
            "device_model: iPhone18,1", "requested_days: 7", "date_range: 2026-11-17 ~ 2026-11-23",
            "api_host: https://api.example.com", "notification_settings: auth=authorized alert=enabled", "files: 1",
        ] {
            XCTAssertTrue(summary.contains(line), line)
        }
        let original = try Data(contentsOf: directory.appendingPathComponent("chatly-2026-11-23.log"))
        XCTAssertEqual(entries[1].data, original)
        XCTAssertEqual(entries[1].method, 8, "日志可压缩，应走 DEFLATE")
        XCTAssertLessThan(entries[1].compressedSize, original.count)
    }

    func testZipIsReadableBySystemUnzip() throws {
        #if os(macOS)
        let zip = directory.appendingPathComponent("check.zip")
        let writer = try ZipArchiveWriter(url: zip)
        try writer.add(name: "summary.txt", data: Data("hello\n".utf8))
        try writer.add(name: "logs/chatly-2026-11-23.log", data: Data(String(repeating: "line\n", count: 1000).utf8))
        try writer.add(name: "empty.txt", data: Data())
        try writer.finish()
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/unzip")
        process.arguments = ["-t", zip.path]
        let pipe = Pipe()
        process.standardOutput = pipe
        process.standardError = pipe
        try process.run()
        process.waitUntilExit()
        let output = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        XCTAssertEqual(process.terminationStatus, 0, output)
        XCTAssertTrue(output.contains("No errors detected"), output)
        #endif
    }

    func testCRC32KnownValue() {
        XCTAssertEqual(CRC32.checksum(Data("123456789".utf8)), 0xCBF4_3926)
        XCTAssertEqual(CRC32.checksum(Data()), 0)
    }
}

/// 测试用的极简 zip 读取（只读本模块写出的格式，按中央目录取条目并解压校验 CRC）。
enum ZipTestReader {
    struct Entry {
        let name: String
        let method: UInt16
        let compressedSize: Int
        let data: Data
    }

    static func read(_ url: URL) throws -> [Entry] {
        let bytes = [UInt8](try Data(contentsOf: url))
        func u16(_ o: Int) -> Int { Int(bytes[o]) | Int(bytes[o + 1]) << 8 }
        func u32(_ o: Int) -> Int { u16(o) | u16(o + 2) << 16 }
        guard let end = (0...(bytes.count - 22)).reversed().first(where: { u32($0) == 0x0605_4b50 }) else {
            throw CocoaError(.fileReadCorruptFile)
        }
        let count = u16(end + 10)
        var cursor = u32(end + 16)
        var entries: [Entry] = []
        for _ in 0..<count {
            guard u32(cursor) == 0x0201_4b50 else { throw CocoaError(.fileReadCorruptFile) }
            let method = UInt16(u16(cursor + 10))
            let crc = UInt32(u32(cursor + 16))
            let compressed = u32(cursor + 20)
            let size = u32(cursor + 24)
            let nameLength = u16(cursor + 28)
            let extra = u16(cursor + 30)
            let comment = u16(cursor + 32)
            let offset = u32(cursor + 42)
            let name = String(decoding: bytes[(cursor + 46)..<(cursor + 46 + nameLength)], as: UTF8.self)
            let localName = u16(offset + 26)
            let localExtra = u16(offset + 28)
            let start = offset + 30 + localName + localExtra
            let payload = Data(bytes[start..<(start + compressed)])
            let data = method == 8 ? try inflate(payload, size: size) : payload
            guard CRC32.checksum(data) == crc else { throw CocoaError(.fileReadCorruptFile) }
            entries.append(Entry(name: name, method: method, compressedSize: compressed, data: data))
            cursor += 46 + nameLength + extra + comment
        }
        return entries
    }

    static func inflate(_ data: Data, size: Int) throws -> Data {
        let decoded = try (data as NSData).decompressed(using: .zlib) as Data
        guard decoded.count == size else { throw CocoaError(.fileReadCorruptFile) }
        return decoded
    }
}
