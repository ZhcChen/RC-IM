<div align="center">
  <img src=".github/assets/logo.png" alt="RC-IM Logo" width="88" height="88" />
  <h1>RC-IM</h1>
  <p><strong>真正全原生四端即时通讯客户端 · 为高性能、跨国协作与企业私有化而生</strong></p>
  <p>True Native 4-Platform Instant Messaging Clients — iOS · Android · macOS · Windows</p>

  <p>
    <img alt="iOS SwiftUI" src="https://img.shields.io/badge/iOS-SwiftUI%20%2F%20GRDB-0A84FF?style=flat-square&logo=apple&logoColor=white" />
    <img alt="Android Compose" src="https://img.shields.io/badge/Android-Kotlin%20%2F%20Compose-3DDC84?style=flat-square&logo=android&logoColor=white" />
    <img alt="Desktop Pure C" src="https://img.shields.io/badge/macOS%20%26%20Windows-Pure%20C%20%2F%20CUI-555555?style=flat-square&logo=c&logoColor=white" />
    <img alt="E2EE OpenMLS" src="https://img.shields.io/badge/E2EE-Rust%20OpenMLS%20(RFC%209420)-CE422B?style=flat-square&logo=rust&logoColor=white" />
    <img alt="License GPL-3.0" src="https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square" />
  </p>

  <p>
    <a href="#产品实机预览">实机预览</a> ·
    <a href="#核心技术壁垒">技术壁垒</a> ·
    <a href="#企业级功能矩阵">功能矩阵</a> ·
    <a href="#商业合作与企业全栈交付"><strong>商业合作</strong></a> ·
    <a href="#源码构建指引">源码构建</a>
  </p>
</div>

---

## 项目简介

**RC-IM** 是一套面向生产环境的**全原生四端即时通讯（IM）客户端开源工程**，覆盖 **iOS / iPadOS、Android、macOS 与 Windows**。

与市面上大量基于 Electron / WebView 套壳、体积动辄数百 MB、低配设备卡顿掉帧的 IM 方案不同，RC-IM 坚持**全平台原生技术栈**：移动端分别采用 **SwiftUI** 与 **Jetpack Compose**，桌面端则采用**纯 C 语言 + 轻量级渲染引擎（CUI）零第三方运行时依赖**架构，结合 **Rust OpenMLS（RFC 9420）端到端加密核心**、**实时双语气泡翻译**与**端侧离线语音转文字**，为跨境业务、海外社群运营及企业级安全通讯提供媲美一线大厂的流畅体验。

> **开源边界说明**：本仓库公开完整的 **4 端原生客户端与共享加密核心源码（GPL-3.0）**；配套的高并发 **Rust/Axum 服务端集群**与**企业级运营管理后台（Admin Console）**作为商业全栈方案独立提供，欢迎洽谈私有化部署、品牌白标与商业授权合作。

---

## 产品实机预览

### 1. 桌面端（macOS & Windows · 纯 C 全原生零依赖）

> 毫秒级冷启动 · 极低内存占用 · 三栏高效工作台 · 内置实时跨语种双语翻译 · 多主题换肤

<table>
  <tr>
    <td align="center" width="50%">
      <img src=".github/assets/desktop-light-3pane.png" alt="Desktop Light 3-Pane with Live Translation" />
      <br />
      <sub><strong>浅色三栏工作台</strong>：会话分组 + 实时双语气泡翻译 + 联系人资料与媒体侧边栏</sub>
    </td>
    <td align="center" width="50%">
      <img src=".github/assets/desktop-dark-violet.png" alt="Desktop Dark Violet Theme" />
      <br />
      <sub><strong>深色主题 + 自定义强调色</strong>：原生暗黑适配，支持多套品牌主色与字体缩放</sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2">
      <img src=".github/assets/desktop-group-poll.png" alt="Desktop Group Poll & Pinned Announcement" width="76%" />
      <br />
      <sub><strong>千人级群聊协同</strong>：置顶公告、群投票、富文本表情、链接自动识别与实时翻译</sub>
    </td>
  </tr>
</table>

### 2. 移动端（iOS / Android 全原生）与 iPadOS 分栏适配

<table>
  <tr>
    <td align="center" width="25%">
      <img src=".github/assets/mobile-chats.png" alt="Mobile Chat List" />
      <br />
      <sub><strong>会话列表与分组</strong></sub>
    </td>
    <td align="center" width="25%">
      <img src=".github/assets/mobile-group-chat.png" alt="Mobile Group Chat" />
      <br />
      <sub><strong>群聊图文、引用与未读定位</strong></sub>
    </td>
    <td align="center" width="25%">
      <img src=".github/assets/mobile-contacts.png" alt="Mobile Contacts" />
      <br />
      <sub><strong>字母索引联系人与扫码</strong></sub>
    </td>
    <td align="center" width="25%">
      <img src=".github/assets/mobile-settings.png" alt="Mobile Settings" />
      <br />
      <sub><strong>隐私、存储与网络诊断</strong></sub>
    </td>
  </tr>
</table>

<p align="center">
  <img src=".github/assets/ipad-split-view.png" alt="iPadOS Adaptive Split View" width="72%" />
  <br />
  <sub><strong>iPadOS 自适应双栏布局</strong>：全面支持大屏分栏、外接键盘快捷键与拖拽发送</sub>
</p>

---

## 核心技术壁垒

### 纯 C 桌面端 vs 传统 Electron 桌面端

| 指标 | RC-IM 纯 C 桌面端（macOS / Windows） | 传统 Electron / WebView 桌面端 |
| --- | --- | --- |
| **核心技术栈** | 纯 C11 + CUI + 系统原生网络/媒体/安全 API | Chromium + Node.js + JavaScript |
| **第三方运行时依赖** | **零运行时依赖**（直接调用系统 TLS / 图片 / 音视频栈） | 内嵌完整浏览器与 V8 运行时 |
| **安装包体量** | **~15–18 MB**（含通用架构与完整素材） | 通常 100–250+ MB |
| **内存与老旧设备表现** | **极低常驻内存、秒级冷启动**，2 核办公机流畅运行 | 空载常占 300 MB–1 GB+ 内存 |
| **数据一致性与离线体验** | 自研轻量持久化存储 + 优先级队列 + 弱网增量补拉 | 依赖重型 IndexedDB / Electron IPC 桥 |

### 全端统一架构一览

| 模块目录 | 覆盖平台 | 核心技术栈 | 关键工程亮点 |
| --- | --- | --- | --- |
| `ios-app/` | **iOS / iPadOS** | Swift / SwiftUI / GRDB / Lottie / Apple Speech | 兼容 iOS 15+、自适应 iPad 分栏、原生离线语音转文字、本地 SQLite 毫秒开房 |
| `android-app/` | **Android** | Kotlin / Jetpack Compose / Room / OkHttp / TinyASR | 64/32 位全 ABI 兼容（含低端 Android Go 机型）、78 语种按需下载离线语音识别、稳定弱网重连 |
| `desktop/` | **macOS & Windows** | Pure C / CUI / NSURLSession / WinHTTP / TinyASR | 单套 C 源码双端原生编译（macOS Universal + Windows x64），内置离线语音转文字，无头 UI 自动化测试覆盖 |
| `e2ee-core/` | **跨端加密核心** | Rust (`OpenMLS` RFC 9420) + C FFI | 端到端加密会话、群组密钥树演进、成员增删前向保密与跨平台状态持久化 |
| `tinyasr-core/` | **离线语音识别核心** | Rust (`tinyasr` / `tinylid`) + C ABI / JNI | 零第三方依赖，支持 78 语种自动识别与 37 套 INT4 语言包按需下载，单端库体积仅 ~1.5–2 MB |

---

## 企业级功能矩阵

- **高性能实时通讯**：单聊 / 千人级群聊、WebSocket 断线退避重连与增量消息补拉、未读锚点精准定位、多设备登录状态同步与远程踢下线。
- **全形态富媒体与交互**：文本 / 图片 / 视频 / 语音 / 文件分片断点上传、媒体画廊分类检索、消息引用回复 / 编辑 / 撤回 / 多选合并转发 / 收藏 / 表情回应 / 群投票 / `@` 提及 / 已读回执明细。
- **跨境与国际化基因**：支持**消息级实时多语种双语翻译**（原文 + 译文同气泡展示）、**8 种界面语言**（简繁中文 / English / Español / Deutsch / Français / 日本語 / Русский / हिन्दी）、端侧离线语音转文字。
- **精细化群组与安全治理**：群主/多级管理员体系、群公告与消息置顶、全员/单人禁言、黑名单与入群审批、邀请链接与二维码名片、防滥用举报、细粒度隐私可见性控制、端到端加密（OpenMLS）。
- **可观测与运维友好**：客户端内置一键**网络诊断工具**、本地日志脱敏导出与受控远程诊断日志上报机制，大幅降低线上客服与排障成本。

---

## 商业合作与企业全栈交付

我们不仅开源了这套经过真实生产环境打磨的 4 端原生客户端，还拥有完整的**高并发服务端、企业管理后台与全栈交付团队**。无论你是**跨境出海团队、企业私有通讯需求方、行业 SaaS 厂商，还是希望基于 RC-IM 快速打造自有品牌 IM 的创业团队**，我们都可以提供成熟、省心的商业合作方案：

### 我们可提供的完整商业能力
1. **私有化部署 & 品牌白标（White-Label）**
   - 配套成熟稳定的 **Rust/Axum + PostgreSQL + Redis** 高性能服务端与 **Vue 3 管理后台（Admin Console）**；
   - 支持一键更换品牌名称、Logo、主题配色、域名、对象存储（S3 / 腾讯云 COS 等）与多端推送通道（APNs / FCM），快速上线属于你的独立品牌 IM。
2. **商业闭源源码授权（Commercial License）**
   - 如果你的产品不适合遵循 GPL-3.0 开源客户端代码，我们提供正式的**商业闭源授权协议**，允许你基于本套 4 端原生代码进行闭源二次开发与商业分发。
3. **垂直行业深度定制开发**
   - 跨境电商 / 客服工单与多语种自动翻译工作流定制；
   - 企业内网安全通讯、组织架构同步、内容审计与风控合规策略定制；
   - 专属语音转文字（ASR）、AI 助理、音视频通话等增值模块集成。
4. **应用商店上架与全生命周期护航**
   - 提供 App Store / Google Play 合规审核指导、macOS 公证与 Windows 签名打包流水线、以及长期版本维护支持。

### 联系我们 / 发起合作

<div align="center">
  <img src=".github/assets/wechat-qr.png" alt="微信商务合作二维码" width="200" />
  <br />
  <p><strong>微信扫码联系商务合作</strong><br /><sub>添加时请备注「<code>RC-IM 合作</code>」并简述需求（私有化部署 / 商业授权 / 定制开发）</sub></p>
</div>

- **在线对接**：也可以直接在本仓库提交 **[GitHub Issue](https://github.com/ZhcChen/RC-IM/issues)**（标题注明 `【商业合作】` 或 `[Business]`），我们会在 24 小时内响应并提供在线演示环境。

---

## 源码构建指引

```text
RC-IM/
├── ios-app/          # iOS / iPadOS 原生客户端（Swift / SwiftUI）
├── android-app/      # Android 原生客户端（Kotlin / Jetpack Compose）
├── desktop/          # macOS & Windows 原生桌面端（Pure C / CUI）
├── e2ee-core/        # 跨端共享 E2EE 核心库（Rust / OpenMLS）
├── tinyasr-core/     # 跨端离线语音识别核心库（Rust / TinyASR）
└── config/client/    # 跨端共享基础表情与文本实体解析规则
```

### 1. 构建共享加密与语音识别核心 (`e2ee-core/` & `tinyasr-core/`)
```bash
cd e2ee-core && cargo test && ./build-mobile.sh macos   # 按需可选 host / android / ios / macos
cd ../tinyasr-core && ./build-clients.sh all            # 按需可选 android / macos / windows / all
```

### 2. 构建与测试 iOS (`ios-app/`)
需要 Xcode（Swift 6.3+ / iOS 15+ SDK）：
```bash
cd e2ee-core && ./build-mobile.sh macos
cd ../ios-app && swift test
# 真机与归档构建：使用 Xcode 打开 RedCodeIM.xcodeproj 并配置你自己的 Apple Development Team
```

### 3. 构建与测试 Android (`android-app/`)
需要 JDK 17+ 与 Android SDK：
```bash
cd android-app
# 运行单元测试
./gradlew :app:testDebugUnitTest -Predcode.unsignedRelease=true
# 构建未签名 Release APK（填入你自己的 API/WS 地址）
./gradlew :app:assembleRelease -Predcode.unsignedRelease=true \
  -Predcode.apiBaseUrl=https://api.example.com \
  -Predcode.wsUrl=wss://api.example.com/ws
```
如需正式签名打包，可复制 `android-app/signing/release-signing.json.example` 为 `android-app/signing/release-signing.json`（已默认 `.gitignore`）并填入你的 JKS 密钥库。

### 4. 构建与测试桌面端 — macOS & Windows (`desktop/`)
需要 CMake 3.24+ 与 Zig C/C++ 工具链：
```bash
# macOS 原生编译与全套单测
cmake -S desktop -B desktop/build -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_TOOLCHAIN_FILE=desktop/cmake/zig-macos.cmake
cmake --build desktop/build -j
./desktop/build/core/core_tests
./desktop/build/ui_tests

# Windows x64 交叉编译（支持在 macOS / Linux 上直接编出 Windows 产物）
cmake -S desktop -B desktop/build-win64 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=desktop/cmake/zig-windows-x86_64.cmake
cmake --build desktop/build-win64 -j
```

---

## 开源协议与商标声明

- **开源协议**：本仓库全部源码采用 **[GNU General Public License v3.0 or later (GPL-3.0-or-later)](LICENSE)** 协议发布，并附带 **Section 7 应用商店分发附加许可**（支持合法合规上架 Apple App Store / Google Play 等分发平台）。
- **商业授权**：如需将本客户端源码用于闭源商业分发或免除 GPL-3.0 开源义务，请联系我们获取商业授权。
- **商标声明**："RC-IM"、"Chatly" 名称、应用图标及相关品牌视觉资产归权利人所有，不在 GPL-3.0 代码开源授权范围内；二次分发请替换为自有品牌标识。
