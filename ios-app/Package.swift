// swift-tools-version: 6.3
import Foundation
import PackageDescription

// e2ee-core 的绝对路径由本 manifest 自身位置推导（ios-app/Package.swift → ../e2ee-core），
// 不依赖 `swift build`/`swift test`/Xcode 的当前工作目录，也适用于被其他本地包（如 desktop-macos）依赖时。
private let e2eeCoreDir = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent()
    .deletingLastPathComponent()
    .appendingPathComponent("e2ee-core")
    .standardizedFileURL
    .path

// macOS 只指向只含通用静态库（arm64 + x86_64）的目录（e2ee-core/build-mobile.sh macos 生成）。
// cargo 的 target/<triple>/release 同时有 .a 与 .dylib，链接器会优先 .dylib 并把构建机绝对路径写进产物，
// 所以不能再指向那里。
private let e2eeMacOSLibraryDir = "\(e2eeCoreDir)/target/macos-universal-static/release"

let package = Package(
    name: "RedCodeIOSApp",
    defaultLocalization: "zh-Hans",
    platforms: [
        .iOS(.v15),
        .macOS(.v13),
    ],
    products: [
        .library(name: "RedCodeE2EECBridge", targets: ["RedCodeE2EECBridge"]),
        .library(name: "RedCodeCore", targets: ["RedCodeCore"]),
        .library(name: "RedCodeNetworking", targets: ["RedCodeNetworking"]),
        .library(name: "RedCodeStorage", targets: ["RedCodeStorage"]),
        .library(name: "RedCodeFeatures", targets: ["RedCodeFeatures"]),
    ],
    dependencies: [
        .package(url: "https://github.com/groue/GRDB.swift.git", from: "7.0.0"),
        // 大表情动效（011 FR-013 / research R8：三端用官方 lottie 库）；lottie-spm 是官方预编译 XCFramework 包。
        .package(url: "https://github.com/airbnb/lottie-spm.git", exact: "4.5.2"),
    ],
    targets: [
        .target(
            name: "RedCodeE2EECBridge",
            linkerSettings: [
                // 所有平台都链接 libredcode_e2ee_core。
                .linkedLibrary("redcode_e2ee_core"),
                // macOS（宿主 `swift test` 与 desktop-macos）：搜索路径由本 manifest 提供，先执行 build-mobile.sh macos。
                .unsafeFlags(["-L\(e2eeMacOSLibraryDir)"], .when(platforms: [.macOS])),
                // iOS 真机/模拟器：搜索路径由 RedCodeIM.xcodeproj 的 LIBRARY_SEARCH_PATHS[sdk=iphoneos*|iphonesimulator*]
                // 提供（ios-device-static / ios-simulator-universal，先执行 build-mobile.sh ios），这里不重复设置。
            ]
        ),
        .target(
            name: "RedCodeCore",
            dependencies: ["RedCodeE2EECBridge"]
        ),
        .target(
            name: "RedCodeNetworking",
            dependencies: ["RedCodeCore"]
        ),
        .target(
            name: "RedCodeStorage",
            dependencies: [
                "RedCodeCore",
                .product(name: "GRDB", package: "GRDB.swift"),
            ]
        ),
        .target(
            name: "RedCodeFeatures",
            dependencies: [
                "RedCodeCore",
                "RedCodeNetworking",
                "RedCodeStorage",
                .product(name: "Lottie", package: "lottie-spm"),
            ],
            resources: [
                // 应用内品牌 Logo（scripts/brand/generate-brand-assets.swift 生成），由 BrandLogo 经 Bundle.module 读取。
                .copy("Resources/Brand/brand_logo.png"),

                .process("Resources/en.lproj"),
                .process("Resources/es.lproj"),
                .process("Resources/ja.lproj"),
                .process("Resources/de.lproj"),
                .process("Resources/fr.lproj"),
                .process("Resources/ru.lproj"),
                .process("Resources/hi.lproj"),
                .process("Resources/zh-Hans.lproj"),
            ]
        ),
        .testTarget(
            name: "RedCodeCoreTests",
            dependencies: ["RedCodeCore"]
        ),
        .testTarget(
            name: "RedCodeNetworkingTests",
            dependencies: [
                "RedCodeCore",
                "RedCodeNetworking",
            ]
        ),
        .testTarget(
            name: "RedCodeStorageTests",
            dependencies: [
                "RedCodeStorage",
                .product(name: "GRDB", package: "GRDB.swift"),
            ]
        ),
        .testTarget(
            name: "RedCodeFeaturesTests",
            dependencies: [
                "RedCodeCore",
                "RedCodeNetworking",
                "RedCodeStorage",
                "RedCodeFeatures",
                .product(name: "Lottie", package: "lottie-spm"),
            ]
        ),
    ],
    swiftLanguageModes: [.v6]
)
