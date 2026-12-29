import SwiftUI

// v4 扫一扫外框（原型 `ui-v4/mobile/pages/contacts.js` scanView + `contacts.css` .scan-*）：
// 全屏黑底取景、透明顶栏、244 圆角取景框（四角白色、外部 45% 遮罩）、主色扫描线、底部三个玻璃圆钮；
// 权限被拒 / 未识别时取景框换成居中的深色玻璃提示卡。相机、识别与跳转沿用 `ScanView` 现有逻辑。

/// 扫码页中间区域显示什么。
enum V4ScanStage: Equatable {
    /// 取景中（扫描线）。
    case scanning
    /// 识别中 / 已识别、正在跳转（取景框变主色 + 转圈或对勾）。
    case recognizing
    case recognized
    /// 相机权限被拒或相机不可用：提示卡“去开启 / 从相册选择”。
    case cameraDenied(undetermined: Bool)
    /// 识别失败：提示卡“重新扫描”。
    case failed(titleKey: String, messageKey: String)
}

extension V4ScanStage {
    /// 识别状态 + 相机权限 → 中间区域（相机不可用且未在显示识别结果时提示开启）。
    static func resolve(phase: ScanPhase, isRecognizing: Bool, cameraAvailable: Bool, cameraUndetermined: Bool) -> V4ScanStage {
        switch phase {
        case .recognized:
            return .recognized
        case .notRecognized(let failure):
            if failure == .cameraPermissionRequired { return .cameraDenied(undetermined: false) }
            return .failed(titleKey: failure.titleKey, messageKey: failure.messageKey)
        case .scanning:
            if isRecognizing { return .recognizing }
            return cameraAvailable ? .scanning : .cameraDenied(undetermined: cameraUndetermined)
        }
    }
}

struct V4ScanContent<Camera: View>: View {
    let stage: V4ScanStage
    let torchOn: Bool
    let torchEnabled: Bool
    let onBack: () -> Void
    let onAlbum: () -> Void
    let onTorch: () -> Void
    let onPrimary: () -> Void
    @ViewBuilder let camera: () -> Camera

    @Environment(\.v4Theme) private var theme

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            cameraLayer.ignoresSafeArea()
            VStack(spacing: 0) {
                // 取景框的框外遮罩会溢出到顶栏区域，顶栏要画在它上面。
                topBar.zIndex(1)
                center
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .padding(.bottom, 120)
            }
            tools
                .frame(maxHeight: .infinity, alignment: .bottom)
                .padding(.bottom, 40)
        }
        .foregroundColor(.white)
        .environment(\.colorScheme, .dark)
        .accessibilityIdentifier("scan-screen")
    }

    // MARK: 取景

    @ViewBuilder
    private var cameraLayer: some View {
        switch stage {
        case .cameraDenied:
            Color.black
        case .scanning:
            camera()
        case .recognizing, .recognized, .failed:
            camera().blur(radius: 14).brightness(-0.3)
        }
    }

    private var topBar: some View {
        ZStack {
            Text(verbatim: RedCodeL10n.string("discover_scan"))
                .font(theme.font(.lg, weight: .semibold))
            HStack {
                Button(action: onBack) {
                    V4Icon("back", size: .md)
                        .frame(width: 36, height: 36)
                        .background(Circle().fill(Color.white.opacity(0.14)))
                        .overlay(Circle().strokeBorder(Color.white.opacity(0.18), lineWidth: 1))
                }
                .buttonStyle(V4PressScaleStyle())
                .accessibilityLabel(Text(verbatim: RedCodeL10n.string("common_back")))
                .accessibilityIdentifier("scan-back")
                Spacer()
            }
        }
        .padding(.horizontal, V4Spacing.topBarPadding)
        .frame(height: V4Spacing.topBarHeight)
    }

    @ViewBuilder
    private var center: some View {
        switch stage {
        case .scanning, .recognizing, .recognized:
            VStack(spacing: 22) {
                V4ScanFrame(stage: stage)
                Text(verbatim: RedCodeL10n.string(stage == .scanning ? "scan_instruction" : "recognizing_qr_code"))
                    .font(theme.font(.md))
                    .foregroundColor(.white.opacity(0.85))
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 40)
                    .accessibilityIdentifier("scan-status")
            }
        case .cameraDenied(let undetermined):
            V4ScanMessageCard(
                icon: "camera",
                title: RedCodeL10n.string("camera_permission_required"),
                message: RedCodeL10n.string(undetermined ? "scan_camera_permission_live" : "v4_scan_camera_denied_body"),
                primaryTitle: RedCodeL10n.string(undetermined ? "scan_enable_camera" : "v4_perm_enable"),
                onPrimary: onPrimary,
                secondaryTitle: RedCodeL10n.string("v4_scan_pick_album"),
                onSecondary: onAlbum
            )
            .accessibilityIdentifier("scan-camera-denied")
        case .failed(let titleKey, let messageKey):
            V4ScanMessageCard(
                icon: "alert",
                title: RedCodeL10n.string(titleKey),
                message: RedCodeL10n.string(messageKey),
                primaryTitle: RedCodeL10n.string("scan_retry"),
                onPrimary: onPrimary
            )
            .accessibilityIdentifier("scan-result")
        }
    }

    private var tools: some View {
        HStack(spacing: 0) {
            Spacer()
            V4ScanToolButton(icon: "image", title: RedCodeL10n.string("discover_gallery"), identifier: "scan-gallery", action: onAlbum)
            Spacer()
            V4ScanToolButton(
                icon: "ct_torch",
                title: RedCodeL10n.string(torchOn ? "v4_scan_torch_off" : "discover_torch"),
                selected: torchOn,
                identifier: "scan-torch",
                action: onTorch
            )
            .disabled(!torchEnabled)
            .opacity(torchEnabled ? 1 : 0.45)
            Spacer()
        }
    }
}

/// 取景框：244×244、圆角 22，四角 38 长、4 宽白色（识别中 / 完成为主色），框外 45% 黑色遮罩。
struct V4ScanFrame: View {
    let stage: V4ScanStage
    @Environment(\.v4Theme) private var theme
    @Environment(\.v4StaticRendering) private var staticRendering

    nonisolated static let side: CGFloat = 244

    var body: some View {
        let cornerColor = stage == .scanning ? Color.white : theme.accent.accent
        ZStack {
            V4ScanCorners()
                .stroke(cornerColor, style: StrokeStyle(lineWidth: 4, lineCap: .butt, lineJoin: .round))
            switch stage {
            case .recognizing:
                V4Spinner(size: 40, color: .white)
            case .recognized:
                V4Icon("check", points: 34)
                    .foregroundColor(.white)
                    .frame(width: 64, height: 64)
                    .background(Circle().fill(theme.accent.accent))
            default:
                scanLine
            }
        }
        .frame(width: Self.side, height: Self.side)
        .background(
            // 框外遮罩：大矩形挖掉圆角框（even-odd）。
            V4ScanMask(cornerRadius: 22)
                .fill(Color.black.opacity(0.45), style: FillStyle(eoFill: true))
                .frame(width: 2_000, height: 2_000)
                .allowsHitTesting(false)
        )
        .accessibilityHidden(true)
    }

    private var scanLine: some View {
        // 改用 TimelineView 驱动扫描线，既避免 iOS 15 repeatForever 捕获首帧未稳定布局，
        // 也彻底修复从 `.recognizing` 切回 `.scanning` 时 `@State sweep` 未复位导致永远卡死的问题。
        Group {
            if staticRendering {
                scanLineBar(offsetY: 60)
                    .opacity(1)
            } else {
                TimelineView(.animation) { context in
                    let period: Double = 2.2
                    let raw = context.date.timeIntervalSinceReferenceDate
                        .truncatingRemainder(dividingBy: period) / period
                    let progress = raw < 0 ? raw + 1 : raw
                    // easeInOut 近似，保持原 2.2s 扫过与淡出观感。
                    let eased = progress < 0.5
                        ? 2 * progress * progress
                        : 1 - pow(-2 * progress + 2, 2) / 2
                    let yStart: CGFloat = 12 - 63
                    let yEnd: CGFloat = 228 - 63
                    scanLineBar(offsetY: yStart + (yEnd - yStart) * eased)
                        .opacity(1 - 0.8 * eased)
                }
            }
        }
        .clipped()
    }

    private func scanLineBar(offsetY: CGFloat) -> some View {
        VStack(spacing: 0) {
            LinearGradient(colors: [theme.accent.accent.opacity(0), theme.accent.accent.opacity(0.22)], startPoint: .top, endPoint: .bottom)
                .frame(height: 60)
            Capsule()
                .fill(theme.accent.accent)
                .frame(height: 3)
                .shadow(color: theme.accent.accent.opacity(0.7), radius: 7)
        }
        .padding(.horizontal, 18)
        .frame(maxHeight: .infinity, alignment: .top)
        .offset(y: offsetY)
    }
}

/// 四个圆角拐角（原型每角 38×38、外侧圆角 22）。
struct V4ScanCorners: Shape {
    func path(in rect: CGRect) -> Path {
        let length: CGFloat = 38
        let radius: CGFloat = 22
        let inset: CGFloat = 2
        let r = rect.insetBy(dx: inset, dy: inset)
        var path = Path()
        // 左上
        path.move(to: CGPoint(x: r.minX, y: r.minY + length))
        path.addLine(to: CGPoint(x: r.minX, y: r.minY + radius))
        path.addArc(tangent1End: CGPoint(x: r.minX, y: r.minY), tangent2End: CGPoint(x: r.minX + radius, y: r.minY), radius: radius - inset)
        path.addLine(to: CGPoint(x: r.minX + length, y: r.minY))
        // 右上
        path.move(to: CGPoint(x: r.maxX - length, y: r.minY))
        path.addLine(to: CGPoint(x: r.maxX - radius, y: r.minY))
        path.addArc(tangent1End: CGPoint(x: r.maxX, y: r.minY), tangent2End: CGPoint(x: r.maxX, y: r.minY + radius), radius: radius - inset)
        path.addLine(to: CGPoint(x: r.maxX, y: r.minY + length))
        // 右下
        path.move(to: CGPoint(x: r.maxX, y: r.maxY - length))
        path.addLine(to: CGPoint(x: r.maxX, y: r.maxY - radius))
        path.addArc(tangent1End: CGPoint(x: r.maxX, y: r.maxY), tangent2End: CGPoint(x: r.maxX - radius, y: r.maxY), radius: radius - inset)
        path.addLine(to: CGPoint(x: r.maxX - length, y: r.maxY))
        // 左下
        path.move(to: CGPoint(x: r.minX + length, y: r.maxY))
        path.addLine(to: CGPoint(x: r.minX + radius, y: r.maxY))
        path.addArc(tangent1End: CGPoint(x: r.minX, y: r.maxY), tangent2End: CGPoint(x: r.minX, y: r.maxY - radius), radius: radius - inset)
        path.addLine(to: CGPoint(x: r.minX, y: r.maxY - length))
        return path
    }
}

/// 大矩形 + 居中 244 圆角框（配合 even-odd 填充做框外遮罩）。
struct V4ScanMask: Shape {
    let cornerRadius: CGFloat

    func path(in rect: CGRect) -> Path {
        var path = Path(rect)
        let side = V4ScanFrame.side
        let hole = CGRect(x: rect.midX - side / 2, y: rect.midY - side / 2, width: side, height: side)
        path.addRoundedRect(in: hole, cornerSize: CGSize(width: cornerRadius, height: cornerRadius), style: .continuous)
        return path
    }
}

/// 居中提示卡（原型 `.scan-msg`）：300 宽、深色玻璃、64 圆图标、标题、说明、主按钮、可选文字按钮。
struct V4ScanMessageCard: View {
    let icon: String
    let title: String
    let message: String
    let primaryTitle: String
    let onPrimary: () -> Void
    var secondaryTitle: String?
    var onSecondary: (() -> Void)?
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 8) {
            V4Icon(icon, points: 32)
                .frame(width: 64, height: 64)
                .background(Circle().fill(Color.white.opacity(0.14)))
                .padding(.bottom, 4)
            Text(verbatim: title)
                .font(theme.font(.lg, weight: .bold))
                .multilineTextAlignment(.center)
            Text(verbatim: message)
                .font(theme.font(.sm))
                .foregroundColor(.white.opacity(0.72))
                .lineSpacing(4)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.bottom, 8)
            Button(action: onPrimary) {
                Text(verbatim: primaryTitle)
                    .font(theme.font(.md, weight: .semibold))
                    .foregroundColor(.white)
                    .frame(maxWidth: .infinity, minHeight: 46)
                    .background(Capsule().fill(theme.accent.accent))
                    .contentShape(Capsule())
            }
            .buttonStyle(V4PressScaleStyle(scale: 0.97))
            .accessibilityIdentifier("scan-primary")
            if let secondaryTitle, let onSecondary {
                Button(action: onSecondary) {
                    Text(verbatim: secondaryTitle)
                        .font(theme.font(.md, weight: .medium))
                        .foregroundColor(.white.opacity(0.85))
                        .padding(10)
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("scan-secondary")
            }
        }
        .foregroundColor(.white)
        .padding(EdgeInsets(top: 26, leading: 22, bottom: 18, trailing: 22))
        .frame(width: 300)
        .background(
            RoundedRectangle(cornerRadius: 24, style: .continuous)
                .fill(Color(.sRGB, red: 40 / 255, green: 40 / 255, blue: 42 / 255, opacity: 0.72))
                .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 24, style: .continuous))
                .overlay(RoundedRectangle(cornerRadius: 24, style: .continuous).strokeBorder(Color.white.opacity(0.12), lineWidth: 1))
        )
    }
}

/// 底部玻璃圆钮（原型 `.scan-tools button`）：56 圆、白 14% 底，选中为白底黑图标。
struct V4ScanToolButton: View {
    let icon: String
    let title: String
    var selected = false
    let identifier: String
    let action: () -> Void
    @Environment(\.v4Theme) private var theme

    var body: some View {
        Button(action: action) {
            VStack(spacing: 8) {
                V4Icon(icon, size: .md)
                    .foregroundColor(selected ? .black : .white)
                    .frame(width: 56, height: 56)
                    .background(Circle().fill(selected ? Color.white : Color.white.opacity(0.14)))
                    .overlay(Circle().strokeBorder(Color.white.opacity(selected ? 0 : 0.18), lineWidth: 1))
                Text(verbatim: title)
                    .font(theme.font(.xs, weight: .medium))
                    .foregroundColor(.white)
                    .lineLimit(1)
                    .minimumScaleFactor(0.8)
            }
            .frame(width: 96)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4PressScaleStyle())
        .accessibilityIdentifier(identifier)
    }
}

/// 示意相机画面（快照与相机不可用时）：原型 `.scan-cam` 的暗色渐变。
struct V4ScanPlaceholderCamera: View {
    var torch = false

    var body: some View {
        ZStack {
            LinearGradient(
                colors: torch
                    ? [Color(white: 0.39), Color(white: 0.23), Color(white: 0.11)]
                    : [Color(white: 0.23), Color(white: 0.11), .black],
                startPoint: UnitPoint(x: 0.2, y: 0),
                endPoint: UnitPoint(x: 0.8, y: 1)
            )
            RadialGradient(colors: [Color.white.opacity(torch ? 0.3 : 0.16), .clear], center: UnitPoint(x: 0.3, y: 0.3), startRadius: 0, endRadius: 220)
            RadialGradient(colors: [Color.white.opacity(0.1), .clear], center: UnitPoint(x: 0.75, y: 0.7), startRadius: 0, endRadius: 180)
        }
        .blur(radius: 2)
    }
}
