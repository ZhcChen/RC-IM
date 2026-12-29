import Foundation
import RedCodeCore

#if canImport(Security)
import Security

public actor KeychainKeyValueStore: KeyValueStore {
    private let service: String
    private let accessGroup: String?
    /// macOS 是否使用 Data Protection Keychain（与 iOS 同语义、不弹钥匙串授权框）。
    /// 需要签名并带 keychain-access-groups/application-identifier 权限；
    /// 未签名（如 `swift test`）时系统返回 `errSecMissingEntitlement`，本实例随即回退到传统钥匙串。
    /// iOS 始终为 `false`：iOS 钥匙串本身即 Data Protection，查询保持改造前原样。
    public private(set) var usesDataProtectionKeychain: Bool

    public init(
        service: String = Bundle.main.bundleIdentifier ?? "com.imchatly.redcodeim",
        accessGroup: String? = nil
    ) {
        self.service = service
        self.accessGroup = accessGroup
        #if os(macOS)
        self.usesDataProtectionKeychain = true
        #else
        self.usesDataProtectionKeychain = false
        #endif
    }

    /// 仅“缺少钥匙串权限”才回退；其它错误照常抛出，避免掩盖真实故障。
    public static func shouldFallBackToLegacyKeychain(status: OSStatus, usingDataProtection: Bool) -> Bool {
        usingDataProtection && status == errSecMissingEntitlement
    }

    /// 执行一次钥匙串调用；macOS Data Protection Keychain 缺权限时关闭该属性并重试一次。
    private func perform(_ body: ([String: Any]) -> OSStatus, key: String) -> OSStatus {
        let status = body(baseQuery(forKey: key))
        guard Self.shouldFallBackToLegacyKeychain(status: status, usingDataProtection: usesDataProtectionKeychain) else {
            return status
        }
        usesDataProtectionKeychain = false
        AppLog.warn("keychain", "Data Protection Keychain 缺少权限，回退传统钥匙串")
        return body(baseQuery(forKey: key))
    }

    #if os(macOS)
    /// Data Protection Keychain 未找到条目时，到传统钥匙串里再找一次；找到就迁移过来（写入后删除旧条目）。
    /// 覆盖“先前版本未签名/缺权限写进传统钥匙串，新版本带权限改读 Data Protection”的升级场景，避免会话与 E2EE 包装密钥丢失。
    private func migrateFromLegacyKeychainIfPresent(forKey key: String) -> Data? {
        guard usesDataProtectionKeychain else { return nil }
        var legacy = baseQuery(forKey: key)
        legacy.removeValue(forKey: kSecUseDataProtectionKeychain as String)
        var lookup = legacy
        lookup[kSecMatchLimit as String] = kSecMatchLimitOne
        lookup[kSecReturnData as String] = true
        var item: CFTypeRef?
        guard SecItemCopyMatching(lookup as CFDictionary, &item) == errSecSuccess, let data = item as? Data else {
            return nil
        }
        var add = baseQuery(forKey: key)
        add[kSecValueData as String] = data
        add[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        let addStatus = SecItemAdd(add as CFDictionary, nil)
        if addStatus == errSecSuccess || addStatus == errSecDuplicateItem {
            _ = SecItemDelete(legacy as CFDictionary)
            AppLog.info("keychain", "已从传统钥匙串迁移条目到 Data Protection Keychain")
        } else {
            AppLog.warn("keychain", "迁移钥匙串条目失败: \(addStatus)")
        }
        return data
    }
    #endif

    public func string(forKey key: String) async throws -> String? {
        var item: CFTypeRef?
        let status = perform({ base in
            var query = base
            query[kSecMatchLimit as String] = kSecMatchLimitOne
            query[kSecReturnData as String] = true
            item = nil
            return SecItemCopyMatching(query as CFDictionary, &item)
        }, key: key)
        if status == errSecItemNotFound {
            #if os(macOS)
            if let migrated = migrateFromLegacyKeychainIfPresent(forKey: key) {
                guard let value = String(data: migrated, encoding: .utf8) else {
                    throw RedCodeError.storage("Keychain 数据格式无效")
                }
                return value
            }
            #endif
            return nil
        }
        guard status == errSecSuccess else {
            throw keychainError("读取 Keychain 失败", status: status)
        }
        guard
            let data = item as? Data,
            let value = String(data: data, encoding: .utf8)
        else {
            throw RedCodeError.storage("Keychain 数据格式无效")
        }
        return value
    }

    public func setString(_ value: String, forKey key: String) async throws {
        let data = Data(value.utf8)
        let attributes: [String: Any] = [
            kSecValueData as String: data,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
        ]

        let updateStatus = perform({ query in
            SecItemUpdate(query as CFDictionary, attributes as CFDictionary)
        }, key: key)
        if updateStatus == errSecSuccess {
            return
        }
        if updateStatus != errSecItemNotFound {
            throw keychainError("更新 Keychain 失败", status: updateStatus)
        }

        let addStatus = perform({ base in
            var query = base
            query.merge(attributes) { _, new in new }
            return SecItemAdd(query as CFDictionary, nil)
        }, key: key)
        guard addStatus == errSecSuccess else {
            throw keychainError("写入 Keychain 失败", status: addStatus)
        }
    }

    public func removeValue(forKey key: String) async throws {
        let status = perform({ query in SecItemDelete(query as CFDictionary) }, key: key)
        guard status == errSecSuccess || status == errSecItemNotFound else {
            throw keychainError("删除 Keychain 失败", status: status)
        }
    }

    private func baseQuery(forKey key: String) -> [String: Any] {
        var query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: key,
        ]
        if let accessGroup, !accessGroup.isEmpty {
            query[kSecAttrAccessGroup as String] = accessGroup
        }
        #if os(macOS)
        if usesDataProtectionKeychain {
            query[kSecUseDataProtectionKeychain as String] = true
        }
        #endif
        return query
    }

    private func keychainError(_ message: String, status: OSStatus) -> RedCodeError {
        RedCodeError.storage("\(message): \(status)")
    }
}
#endif
