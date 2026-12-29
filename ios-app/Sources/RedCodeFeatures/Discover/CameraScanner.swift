#if canImport(UIKit)
import AVFoundation
import SwiftUI
import UIKit

/// AVCaptureSession 封装：所有会话操作都在专用串行队列执行；检测到二维码时回调字符串。
final class CameraSessionBox: @unchecked Sendable {
    let session = AVCaptureSession()
    private let queue = DispatchQueue(label: "com.imchatly.redcodeim.scan-session")
    private let metadataDelegate = QrMetadataDelegate()
    private var configured = false

    /// 配置输入输出；返回是否成功以及是否有手电筒。
    func configure(onCode: @escaping @Sendable (String) -> Void, completion: @escaping @Sendable (Bool, Bool) -> Void) {
        queue.async { [self] in
            if configured {
                completion(true, Self.hasTorch())
                return
            }
            guard let device = AVCaptureDevice.default(for: .video),
                  let input = try? AVCaptureDeviceInput(device: device)
            else {
                completion(false, false)
                return
            }
            session.beginConfiguration()
            defer { session.commitConfiguration() }
            guard session.canAddInput(input) else {
                completion(false, false)
                return
            }
            session.addInput(input)
            let output = AVCaptureMetadataOutput()
            guard session.canAddOutput(output) else {
                completion(false, false)
                return
            }
            session.addOutput(output)
            metadataDelegate.onCode = onCode
            output.setMetadataObjectsDelegate(metadataDelegate, queue: .main)
            if output.availableMetadataObjectTypes.contains(.qr) {
                output.metadataObjectTypes = [.qr]
            }
            configured = true
            completion(true, device.hasTorch)
        }
    }

    func start() {
        queue.async { [self] in
            if configured, !session.isRunning { session.startRunning() }
        }
    }

    func stop() {
        queue.async { [self] in
            if session.isRunning { session.stopRunning() }
            Self.applyTorch(false)
        }
    }

    func setTorch(_ on: Bool) {
        queue.async { Self.applyTorch(on) }
    }

    private static func hasTorch() -> Bool {
        AVCaptureDevice.default(for: .video)?.hasTorch ?? false
    }

    private static func applyTorch(_ on: Bool) {
        guard let device = AVCaptureDevice.default(for: .video), device.hasTorch else { return }
        do {
            try device.lockForConfiguration()
            device.torchMode = on ? .on : .off
            device.unlockForConfiguration()
        } catch {}
    }
}

final class QrMetadataDelegate: NSObject, AVCaptureMetadataOutputObjectsDelegate, @unchecked Sendable {
    var onCode: (@Sendable (String) -> Void)?

    func metadataOutput(
        _ output: AVCaptureMetadataOutput,
        didOutput metadataObjects: [AVMetadataObject],
        from connection: AVCaptureConnection
    ) {
        for case let object as AVMetadataMachineReadableCodeObject in metadataObjects {
            if let value = object.stringValue, !value.isEmpty {
                onCode?(value)
                return
            }
        }
    }
}

enum CameraAccess: Equatable {
    case undetermined
    case authorized
    case denied
}

/// 相机权限、会话与手电筒状态。
@MainActor
final class CameraScannerModel: ObservableObject {
    @Published private(set) var access: CameraAccess
    @Published private(set) var hasTorch = false
    @Published private(set) var cameraFailed = false

    let box = CameraSessionBox()
    private var onCode: (@MainActor (String) -> Void)?
    private var wantsRunning = false

    init() {
        access = Self.currentAccess()
    }

    private static func currentAccess() -> CameraAccess {
        switch AVCaptureDevice.authorizationStatus(for: .video) {
        case .authorized: .authorized
        case .notDetermined: .undetermined
        default: .denied
        }
    }

    func bind(onCode: @escaping @MainActor (String) -> Void) {
        self.onCode = onCode
    }

    /// 回到前台或首次进入：同步权限并在已授权时启动。
    func refresh() async {
        wantsRunning = true
        access = Self.currentAccess()
        if access == .undetermined {
            let granted = await AVCaptureDevice.requestAccess(for: .video)
            access = granted ? .authorized : .denied
        }
        guard wantsRunning else { return }
        if access == .authorized { startSession() } else { stop() }
    }

    func startSession() {
        wantsRunning = true
        cameraFailed = false
        box.configure(
            onCode: { [weak self] value in
                Task { @MainActor in self?.onCode?(value) }
            },
            completion: { [weak self] ok, torch in
                Task { @MainActor in
                    guard let self else { return }
                    self.hasTorch = torch
                    self.cameraFailed = !ok
                    if ok, self.wantsRunning { self.box.start() }
                }
            }
        )
    }

    func stop() {
        wantsRunning = false
        box.stop()
    }

    func setTorch(_ on: Bool) {
        box.setTorch(on)
    }

    func openSettings() {
        guard let url = URL(string: UIApplication.openSettingsURLString) else { return }
        UIApplication.shared.open(url)
    }
}

/// 相机预览（AVCaptureVideoPreviewLayer，铺满裁切）。
struct CameraPreviewView: UIViewRepresentable {
    let session: AVCaptureSession

    final class PreviewUIView: UIView {
        override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
        var previewLayer: AVCaptureVideoPreviewLayer { layer as! AVCaptureVideoPreviewLayer }
    }

    func makeUIView(context: Context) -> PreviewUIView {
        let view = PreviewUIView()
        view.previewLayer.session = session
        view.previewLayer.videoGravity = .resizeAspectFill
        return view
    }

    func updateUIView(_ uiView: PreviewUIView, context: Context) {}
}
#endif
