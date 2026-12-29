import Foundation
#if canImport(Darwin)
import Darwin
import MachO

/// 致命信号捕获（SIGABRT / SIGSEGV / SIGBUS / SIGILL / SIGFPE / SIGTRAP）。
///
/// 信号处理器内只做最小落盘：直接 `write(2)` 到启动时预先打开的转储文件，所有缓冲区都在安装时预分配，
/// 处理器内不分配内存、不做 Swift 字符串/集合操作、不加锁、不用 Foundation。
/// 唯一例外是 `backtrace()`：它不是严格的 async-signal-safe，安装时已预热一次（避免首次调用时加载库），
/// 业界（含多数开源崩溃库的简易模式）普遍接受这个折中；若崩溃发生在堆损坏处，取栈可能失败，此时只丢堆栈、仍写信号号。
/// 转储为文本（见 `SignalDumpConverter`），下次启动转换为待上报 JSON。
enum SignalCrashHandler {
    static let signals: [Int32] = [SIGABRT, SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP]
    static let maxFrames = 64
    static let magic = "RCSIG1"

    // 以下全局由 `install` 在主线程预先写好，信号处理器只读。
    nonisolated(unsafe) private static var dumpFD: Int32 = -1
    nonisolated(unsafe) private static var header: UnsafeMutablePointer<CChar>?
    nonisolated(unsafe) private static var headerLength = 0
    nonisolated(unsafe) private static var frames: UnsafeMutablePointer<UnsafeMutableRawPointer?>?
    nonisolated(unsafe) private static var scratch: UnsafeMutablePointer<CChar>?
    nonisolated(unsafe) private static var installed = false
    /// NSException 处理器已落盘时置位，避免随后的 abort() 再写一份重复转储。
    nonisolated(unsafe) private static var suppressed = false

    static func suppressDump() { suppressed = true }

    /// 安装信号处理器。`dumpURL` 必须在调用前已被上一次转储的转换流程处理完（本函数会截断它）。
    @discardableResult
    static func install(dumpURL: URL, info: ClientDeviceInfo) -> Bool {
        guard !installed else { return true }
        let fd = open(dumpURL.path, O_WRONLY | O_CREAT | O_TRUNC, 0o600)
        guard fd >= 0 else { return false }
        dumpFD = fd

        var headerText = "\(magic)\n"
        headerText += "app=\(oneLine(info.appVersionLabel))\n"
        headerText += "device=\(oneLine(info.deviceModelLabel))\n"
        let base = _dyld_get_image_header(0).map { UInt(bitPattern: $0) } ?? 0
        headerText += "base=0x\(String(base, radix: 16))\n"
        headerText += "size=0x\(String(mainImageTextSize(), radix: 16))\n"
        let imageName = ((Bundle.main.executablePath ?? "app") as NSString).lastPathComponent
        headerText += "image=\(oneLine(imageName))\n"
        header = strdup(headerText)
        headerLength = headerText.utf8.count

        frames = .allocate(capacity: maxFrames)
        scratch = .allocate(capacity: 32)
        // 预热 backtrace，避免在信号上下文里首次触发动态库加载。
        _ = backtrace(frames, Int32(maxFrames))

        // 备用信号栈，使栈溢出引起的 SIGSEGV 也能执行处理器。
        let altSize = 64 * 1024
        var altStack = stack_t(ss_sp: UnsafeMutableRawPointer.allocate(byteCount: altSize, alignment: 16), ss_size: altSize, ss_flags: 0)
        sigaltstack(&altStack, nil)

        for signalNumber in signals {
            var action = sigaction()
            action.__sigaction_u.__sa_handler = { number in SignalCrashHandler.handle(number) }
            sigemptyset(&action.sa_mask)
            action.sa_flags = SA_ONSTACK
            sigaction(signalNumber, &action, nil)
        }
        installed = true
        return true
    }

    /// 主可执行文件 `__TEXT` 段大小：下次启动（新的 ASLR 基址）无法再用 dladdr 解析主程序帧，只能靠「基址+偏移」。
    private static func mainImageTextSize() -> UInt {
        guard let rawHeader = _dyld_get_image_header(0) else { return 0 }
        let machHeader = UnsafeRawPointer(rawHeader).assumingMemoryBound(to: mach_header_64.self)
        var command = UnsafeRawPointer(machHeader).advanced(by: MemoryLayout<mach_header_64>.size)
        for _ in 0..<machHeader.pointee.ncmds {
            let loadCommand = command.assumingMemoryBound(to: load_command.self).pointee
            if loadCommand.cmd == UInt32(LC_SEGMENT_64) {
                var segment = command.assumingMemoryBound(to: segment_command_64.self).pointee
                let isText = withUnsafeBytes(of: &segment.segname) { bytes in
                    String(cString: bytes.bindMemory(to: CChar.self).baseAddress!) == "__TEXT"
                }
                if isText { return UInt(segment.vmsize) }
            }
            command = command.advanced(by: Int(loadCommand.cmdsize))
        }
        return 0
    }

    private static func oneLine(_ text: String) -> String {
        text.replacingOccurrences(of: "\n", with: " ").replacingOccurrences(of: "\r", with: " ")
    }

    // MARK: 信号上下文（仅 async-signal-safe 调用）

    private static func handle(_ number: Int32) {
        if !suppressed, dumpFD >= 0, let header, let frames, let scratch {
            _ = write(dumpFD, header, headerLength)
            emit("sig=")
            emitNumber(UInt(truncatingIfNeeded: number), radix: 10, scratch)
            emit("\ntime=")
            emitNumber(UInt(truncatingIfNeeded: time(nil)), radix: 10, scratch)
            emit("\nframes\n")
            let count = Int(backtrace(frames, Int32(maxFrames)))
            var index = 0
            while index < count {
                emit("0x")
                emitNumber(UInt(bitPattern: frames[index]), radix: 16, scratch)
                emit("\n")
                index += 1
            }
            fsync(dumpFD)
            close(dumpFD)
            dumpFD = -1
        }
        // 恢复默认处理并重新触发，让系统照常生成崩溃日志 / MetricKit 诊断。
        signal(number, SIG_DFL)
        raise(number)
    }

    private static func emit(_ text: StaticString) {
        _ = write(dumpFD, text.utf8Start, text.utf8CodeUnitCount)
    }

    private static func emitNumber(_ value: UInt, radix: UInt, _ scratch: UnsafeMutablePointer<CChar>) {
        var remaining = value
        var position = 31
        scratch[position] = 0
        repeat {
            position -= 1
            let digit = remaining % radix
            scratch[position] = CChar(digit < 10 ? 48 + digit : 87 + digit)
            remaining /= radix
        } while remaining > 0 && position > 0
        _ = write(dumpFD, scratch + position, 31 - position)
    }
}

/// 把信号转储文本转换成待上报条目。地址通过 `resolve` 符号化（生产用 `dladdr`；崩溃后同一次开机内
/// 系统库地址仍然有效，主程序用「镜像名+偏移」便于离线符号化）。
enum SignalDumpConverter {
    static func convert(
        dump: String,
        now: Date = Date(),
        resolve: (UInt) -> String? = SignalDumpConverter.dladdrResolve
    ) -> PendingCrash? {
        let lines = dump.split(separator: "\n", omittingEmptySubsequences: false).map(String.init)
        guard lines.first == SignalCrashHandler.magic else { return nil }
        var fields: [String: String] = [:]
        var addresses: [UInt] = []
        var inFrames = false
        for line in lines.dropFirst() {
            if inFrames {
                if line.hasPrefix("0x"), let value = UInt(line.dropFirst(2), radix: 16) { addresses.append(value) }
            } else if line == "frames" {
                inFrames = true
            } else if let separator = line.firstIndex(of: "=") {
                fields[String(line[..<separator])] = String(line[line.index(after: separator)...])
            }
        }
        guard let signalNumber = fields["sig"].flatMap({ Int32($0) }) else { return nil }
        let name = signalName(signalNumber)
        let base = fields["base"].flatMap { UInt($0.dropFirst(2), radix: 16) } ?? 0
        let size = fields["size"].flatMap { UInt($0.dropFirst(2), radix: 16) } ?? 0
        let imageName = fields["image"] ?? "app"
        let texts = addresses.map { address -> String in
            let text: String
            if base > 0, address >= base, address - base < size {
                // 主程序帧：「镜像名 +0x偏移」，ASLR 无关，可用 dSYM 离线符号化。
                text = "\(imageName) +0x\(String(address - base, radix: 16))"
            } else {
                text = resolve(address) ?? "0x" + String(address, radix: 16)
            }
            return text
        }
        // 去掉处理器自身的帧（backtrace/handle/…/_sigtramp），保留从崩溃现场开始的堆栈。
        let relevant = texts.firstIndex(where: { $0.contains("_sigtramp") }).map { Array(texts[($0 + 1)...]) } ?? texts
        let stackLines = relevant.enumerated().map { "\($0.offset) \($0.element)" }
        let stack = stackLines.isEmpty ? "(no frames)" : stackLines.joined(separator: "\n")
        let occurred = fields["time"].flatMap { TimeInterval($0) }.map { Date(timeIntervalSince1970: $0) } ?? now
        let version = fields["app"] ?? "unknown"
        let device = fields["device"]
        let record = CrashRecord(
            occurredAt: CrashRecordFactory.isoString(occurred),
            appVersion: version,
            deviceModel: device,
            threadName: nil,
            exceptionClass: name,
            exceptionMessage: "Fatal signal \(signalNumber) (\(name))",
            stack: stack,
            logLines: CrashRecordFactory.metadataLines(source: .signal, appVersion: version, device: device)
        )
        return PendingCrash(
            fingerprint: CrashFingerprint.make(exceptionClass: name, stack: stack),
            source: .signal,
            record: record
        )
    }

    static func signalName(_ number: Int32) -> String { SignalNames.name(number) }

    /// `dladdr` 符号化：`镜像名 +0x镜像内偏移 符号+符号内偏移`。
    static func dladdrResolve(_ address: UInt) -> String? {
        guard let pointer = UnsafeRawPointer(bitPattern: address) else { return nil }
        var info = Dl_info()
        guard dladdr(pointer, &info) != 0, let imagePath = info.dli_fname else { return nil }
        let image = (String(cString: imagePath) as NSString).lastPathComponent
        let imageOffset = address &- UInt(bitPattern: info.dli_fbase)
        var text = "\(image) +0x\(String(imageOffset, radix: 16))"
        if let symbol = info.dli_sname {
            let symbolOffset = address &- UInt(bitPattern: info.dli_saddr)
            text += " \(String(cString: symbol))+\(symbolOffset)"
        }
        return text
    }
}
#endif
