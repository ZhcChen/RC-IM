package com.redcode.im.androidapp.feature.discover

/**
 * 扫一扫 v4 外框的显示状态（011 T031，原型 `scan`、`scan/recognizing`、`scan/invalid`、`scan/denied`）。
 * [frozen]：相机画面模糊变暗（结果 / 提示卡盖在上面）；[showFrame]：显示取景框与框外遮罩。
 */
enum class ScanVisualState(val frozen: Boolean, val showFrame: Boolean) {
    Scanning(frozen = false, showFrame = true),
    Recognizing(frozen = false, showFrame = true),
    LoginRecognized(frozen = true, showFrame = true),
    NotRecognized(frozen = true, showFrame = false),
    CameraDenied(frozen = false, showFrame = false),
}

/**
 * - 识别到登录二维码：底部确认卡片（相册识别时即使相机未授权也一样）；
 * - 相机未授权：取景区换成“需要相机权限”提示卡（可从相册选择）；
 * - 未识别 / 加载用户失败：提示卡 + 重新扫描；
 * - 正在识别、或已识别出用户 / 群邀请正在跳转：取景框转圈；
 * - 其余：扫描中。
 */
fun scanVisualState(cameraGranted: Boolean, phase: ScanPhase, isRecognizing: Boolean, hasResultTarget: Boolean): ScanVisualState =
    when {
        phase == ScanPhase.Recognized && !hasResultTarget -> ScanVisualState.LoginRecognized
        !cameraGranted -> ScanVisualState.CameraDenied
        phase == ScanPhase.NotRecognized -> ScanVisualState.NotRecognized
        isRecognizing || hasResultTarget -> ScanVisualState.Recognizing
        else -> ScanVisualState.Scanning
    }

/** 扫描线透明度（原型 `@keyframes ct-scanline`）：前 12% 淡入、后 12% 淡出，中间不透明。 */
fun scanLineAlpha(progress: Float): Float =
    when {
        progress < 0f || progress > 1f -> 0f
        progress < 0.12f -> progress / 0.12f
        progress > 0.88f -> (1f - progress) / 0.12f
        else -> 1f
    }
