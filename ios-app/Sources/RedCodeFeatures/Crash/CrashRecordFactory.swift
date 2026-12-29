import Foundation
import RedCodeCore

/// 把各来源的原始崩溃信息（NSException / MetricKit）整理成待上报条目；纯函数，便于单测。
public enum CrashRecordFactory {
    static func isoString(_ date: Date) -> String {
        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return formatter.string(from: date)
    }

    /// 放进 `log_lines` 的元数据（服务端没有 platform / os / 指纹字段）。不含账号、令牌、消息或个人信息。
    static func metadataLines(source: PendingCrash.Source, appVersion: String, device: String?) -> String {
        var lines = ["platform=\(ClientPlatform.current.identifier)", "source=\(source.rawValue)", "app=\(appVersion)"]
        if let device { lines.append("device=\(device)") }
        return lines.joined(separator: "\n")
    }

    public static func exceptionCrash(
        name: String,
        reason: String?,
        callStackSymbols: [String],
        threadName: String?,
        info: ClientDeviceInfo,
        now: Date = Date()
    ) -> PendingCrash {
        let exceptionClass = "NSException/\(name)"
        let stack = callStackSymbols.isEmpty ? "(no frames)" : callStackSymbols.joined(separator: "\n")
        let message = reason.map { String(CrashRedactor.redact($0).prefix(CrashLimits.reasonCharacters)) }
        let record = CrashRecord(
            occurredAt: isoString(now),
            appVersion: info.appVersionLabel,
            deviceModel: info.deviceModelLabel,
            threadName: threadName,
            exceptionClass: exceptionClass,
            exceptionMessage: message,
            stack: stack,
            logLines: metadataLines(source: .exception, appVersion: info.appVersionLabel, device: info.deviceModelLabel)
        )
        return PendingCrash(
            fingerprint: CrashFingerprint.make(exceptionClass: exceptionClass, stack: stack),
            source: .exception,
            record: record
        )
    }
}

/// MetricKit `MXCrashDiagnostic` 的平台无关输入（便于在 macOS 单测中构造）。
public struct MetricKitCrashInput: Sendable {
    public var exceptionType: Int?
    public var exceptionCode: Int?
    public var signal: Int?
    public var terminationReason: String?
    /// `MXCallStackTree.jsonRepresentation()`。
    public var callStackTreeJSON: Data
    public var appVersion: String?
    public var buildVersion: String?
    public var deviceType: String?
    public var osVersion: String?
    public var timestamp: Date

    public init(
        exceptionType: Int? = nil,
        exceptionCode: Int? = nil,
        signal: Int? = nil,
        terminationReason: String? = nil,
        callStackTreeJSON: Data,
        appVersion: String? = nil,
        buildVersion: String? = nil,
        deviceType: String? = nil,
        osVersion: String? = nil,
        timestamp: Date
    ) {
        self.exceptionType = exceptionType
        self.exceptionCode = exceptionCode
        self.signal = signal
        self.terminationReason = terminationReason
        self.callStackTreeJSON = callStackTreeJSON
        self.appVersion = appVersion
        self.buildVersion = buildVersion
        self.deviceType = deviceType
        self.osVersion = osVersion
        self.timestamp = timestamp
    }
}

public enum MetricKitCrashMapper {
    public static func pendingCrash(from input: MetricKitCrashInput, fallback: ClientDeviceInfo) -> PendingCrash {
        let signalName = input.signal.map { SignalNames.name(Int32(truncatingIfNeeded: $0)) }
        let exceptionName = input.exceptionType.map(machExceptionName)
        let exceptionClass = "MetricKit/" + [exceptionName, signalName].compactMap { $0 }.joined(separator: "+")
            .nonEmpty(or: "crash")
        let stack = frames(from: input.callStackTreeJSON)
        let stackText = stack.isEmpty ? "(no frames)" : stack.enumerated().map { "\($0.offset) \($0.element)" }.joined(separator: "\n")

        let appVersion = [input.appVersion, input.buildVersion.map { "(\($0))" }].compactMap { $0 }.joined(separator: " ")
            .nonEmpty(or: fallback.appVersionLabel)
        let device = [input.deviceType, input.osVersion.map { "(\($0))" }].compactMap { $0 }.joined(separator: " ")
            .nonEmpty(or: fallback.deviceModelLabel)
        var details: [String] = []
        if let code = input.exceptionCode { details.append("exception_code=\(code)") }
        if let reason = input.terminationReason, !reason.isEmpty {
            details.append("termination=\(String(CrashRedactor.redact(reason).prefix(CrashLimits.reasonCharacters)))")
        }
        let record = CrashRecord(
            occurredAt: CrashRecordFactory.isoString(input.timestamp),
            appVersion: appVersion,
            deviceModel: device,
            threadName: nil,
            exceptionClass: exceptionClass,
            exceptionMessage: details.isEmpty ? nil : details.joined(separator: "; "),
            stack: stackText,
            logLines: CrashRecordFactory.metadataLines(source: .metrickit, appVersion: appVersion, device: device)
        )
        return PendingCrash(
            fingerprint: CrashFingerprint.make(exceptionClass: exceptionClass, stack: stackText),
            source: .metrickit,
            record: record
        )
    }

    /// 取崩溃线程（`threadAttributed`，无则第一条）从根到叶的最深帧链：`二进制名 +0x偏移`。
    static func frames(from json: Data) -> [String] {
        guard
            let root = try? JSONSerialization.jsonObject(with: json) as? [String: Any],
            let stacks = root["callStacks"] as? [[String: Any]], !stacks.isEmpty
        else { return [] }
        let stack = stacks.first(where: { ($0["threadAttributed"] as? Bool) == true }) ?? stacks[0]
        var result: [String] = []
        var current = (stack["callStackRootFrames"] as? [[String: Any]])?.first
        while let frame = current, result.count < 128 {
            let binary = frame["binaryName"] as? String ?? "?"
            let offset = (frame["offsetIntoBinaryTextSegment"] as? NSNumber)?.uint64Value ?? 0
            result.append("\(binary) +0x\(String(offset, radix: 16))")
            current = (frame["subFrames"] as? [[String: Any]])?.first
        }
        return result
    }

    static func machExceptionName(_ type: Int) -> String {
        switch type {
        case 1: "EXC_BAD_ACCESS"
        case 2: "EXC_BAD_INSTRUCTION"
        case 3: "EXC_ARITHMETIC"
        case 4: "EXC_EMULATION"
        case 5: "EXC_SOFTWARE"
        case 6: "EXC_BREAKPOINT"
        case 10: "EXC_CRASH"
        case 11: "EXC_RESOURCE"
        case 12: "EXC_GUARD"
        default: "EXC_\(type)"
        }
    }
}

enum SignalNames {
    static func name(_ number: Int32) -> String {
        switch number {
        case 6: "SIGABRT"
        case 11: "SIGSEGV"
        case 10: "SIGBUS"
        case 4: "SIGILL"
        case 8: "SIGFPE"
        case 5: "SIGTRAP"
        case 9: "SIGKILL"
        default: "SIG\(number)"
        }
    }
}

private extension String {
    func nonEmpty(or fallback: String) -> String { isEmpty ? fallback : self }
}
