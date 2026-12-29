import Foundation
import RedCodeCore
import RedCodeNetworking
#if canImport(MetricKit) && os(iOS)
import MetricKit
#endif

/// 崩溃上报入口：App 启动最早时机调用 `CrashReporting.start(environment:)`。
///
/// 1. 先把上一次运行留下的信号转储转换成待上报条目；
/// 2. 安装 NSException 未捕获处理器（链式保留旧处理器）与致命信号处理器；
/// 3. 订阅 MetricKit 诊断（iOS 14+，其 `MXCrashDiagnostic` 在崩溃后下次启动送达）；
/// 4. 后台上报所有待上报条目（匿名，与登录态无关，失败保留重试）。
public enum CrashReporting {
    nonisolated(unsafe) private static var service: CrashReportService?
    nonisolated(unsafe) private static var info: ClientDeviceInfo?
    nonisolated(unsafe) private static var previousExceptionHandler: (@convention(c) (NSException) -> Void)?
    nonisolated(unsafe) private static var started = false
    #if canImport(MetricKit) && os(iOS)
    nonisolated(unsafe) private static var metricKitCollector: AnyObject?
    #endif

    /// UI 测试夹具等场景不应安装全局处理器或上报。
    public static func shouldStart(arguments: [String] = ProcessInfo.processInfo.arguments) -> Bool {
        !arguments.contains(where: { $0.hasPrefix("--redcode-ui-testing") })
    }

    public static func start(
        environment: RedCodeEnvironment,
        rootDirectory: URL = CrashFileStore.defaultRoot(),
        deviceInfo: ClientDeviceInfo = .current()
    ) {
        guard !started, shouldStart() else { return }
        started = true
        info = deviceInfo
        let store = CrashFileStore(rootDirectory: rootDirectory)
        guard let service = try? CrashReportService(store: store, environment: environment) else { return }
        Self.service = service

        #if canImport(Darwin)
        ingestSignalDump(store: store, service: service)
        #endif
        installExceptionHandler()
        #if canImport(Darwin)
        try? FileManager.default.createDirectory(at: rootDirectory, withIntermediateDirectories: true)
        SignalCrashHandler.install(dumpURL: store.signalDumpURL, info: deviceInfo)
        #endif
        #if canImport(MetricKit) && os(iOS)
        let collector = MetricKitCrashCollector { input in
            service.record(MetricKitCrashMapper.pendingCrash(from: input, fallback: deviceInfo))
            Task.detached(priority: .utility) { await service.uploadPending() }
        }
        collector.start()
        metricKitCollector = collector
        #endif

        Task.detached(priority: .utility) { await service.uploadPending() }
    }

    #if canImport(Darwin)
    /// 上一次运行若因致命信号退出，转储文件非空：转换、入队并删除。
    static func ingestSignalDump(store: CrashFileStore, service: CrashReportService) {
        let url = store.signalDumpURL
        defer { try? FileManager.default.removeItem(at: url) }
        guard
            let data = try? Data(contentsOf: url), !data.isEmpty,
            let text = String(data: data, encoding: .utf8),
            let crash = SignalDumpConverter.convert(dump: text)
        else { return }
        AppLog.warn("crash", "previous run ended with a fatal signal (crash report queued)")
        service.record(crash)
    }
    #endif

    private static func installExceptionHandler() {
        previousExceptionHandler = NSGetUncaughtExceptionHandler()
        NSSetUncaughtExceptionHandler { exception in
            CrashReporting.handleException(exception)
        }
    }

    private static func handleException(_ exception: NSException) {
        // 诊断日志：异常名、原因（经脱敏）与前 40 帧，随后同步落盘，尽量在进程退出前写完。
        let frames = exception.callStackSymbols.prefix(40).joined(separator: "\n")
        AppLog.error("crash", "uncaught exception name=\(exception.name.rawValue) reason=\(exception.reason ?? "-")\n\(frames)")
        AppLog.flushSync()
        if let service, let info {
            let crash = CrashRecordFactory.exceptionCrash(
                name: exception.name.rawValue,
                reason: exception.reason,
                callStackSymbols: exception.callStackSymbols,
                threadName: Thread.isMainThread ? "main" : Thread.current.name,
                info: info
            )
            service.record(crash)
        }
        #if canImport(Darwin)
        SignalCrashHandler.suppressDump()
        #endif
        previousExceptionHandler?(exception)
    }
}

#if canImport(MetricKit) && os(iOS)
/// 订阅 `MXMetricManager`，把 `MXCrashDiagnostic` 转成平台无关的输入交给回调。
final class MetricKitCrashCollector: NSObject, MXMetricManagerSubscriber, @unchecked Sendable {
    private let handler: @Sendable (MetricKitCrashInput) -> Void

    init(handler: @escaping @Sendable (MetricKitCrashInput) -> Void) {
        self.handler = handler
    }

    func start() {
        MXMetricManager.shared.add(self)
        // 启动前已送达、尚未处理的诊断。
        didReceive(MXMetricManager.shared.pastDiagnosticPayloads)
    }

    func didReceive(_ payloads: [MXDiagnosticPayload]) {
        for payload in payloads {
            for diagnostic in payload.crashDiagnostics ?? [] {
                let meta = diagnostic.metaData
                handler(
                    MetricKitCrashInput(
                        exceptionType: diagnostic.exceptionType?.intValue,
                        exceptionCode: diagnostic.exceptionCode?.intValue,
                        signal: diagnostic.signal?.intValue,
                        terminationReason: diagnostic.terminationReason,
                        callStackTreeJSON: diagnostic.callStackTree.jsonRepresentation(),
                        appVersion: diagnostic.applicationVersion,
                        buildVersion: meta.applicationBuildVersion,
                        deviceType: meta.deviceType,
                        osVersion: meta.osVersion,
                        timestamp: payload.timeStampEnd
                    )
                )
            }
        }
    }
}
#endif
