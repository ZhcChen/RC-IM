import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 注册账号手机号规则（`GET /settings/general` 的 `account_phone_rule`）在登录 / 注册表单上的行为。
@MainActor
final class AccountPhoneRuleTests: XCTestCase {
    private let mexico = AccountPhoneRule(countryCode: "52", localLength: 10)

    // MARK: 纯逻辑

    func testFilterKeepsDigitsOnlyAndTruncatesToLocalLength() {
        XCTAssertEqual(AccountPhoneInput.filterLocalNumber("55 1234-5678", rule: mexico), "5512345678")
        XCTAssertEqual(AccountPhoneInput.filterLocalNumber("ab55c", rule: mexico), "55")
        XCTAssertEqual(AccountPhoneInput.filterLocalNumber("551234567890", rule: mexico), "5512345678")
        XCTAssertEqual(AccountPhoneInput.filterLocalNumber("５５12", rule: mexico), "12")
        XCTAssertEqual(AccountPhoneInput.filterLocalNumber("", rule: mexico), "")
    }

    func testFilterStripsPastedCountryCodeWhenFullNumber() {
        XCTAssertEqual(AccountPhoneInput.filterLocalNumber("+52 55 1234 5678", rule: mexico), "5512345678")
        XCTAssertEqual(AccountPhoneInput.filterLocalNumber("525512345678", rule: mexico), "5512345678")
        // 位数不等于「区号 + 本地位数」时不猜测区号，只截断。
        XCTAssertEqual(AccountPhoneInput.filterLocalNumber("52551234567", rule: mexico), "5255123456")
    }

    func testCompletenessAndFullAccount() {
        XCTAssertTrue(AccountPhoneInput.isComplete("5512345678", rule: mexico))
        XCTAssertFalse(AccountPhoneInput.isComplete("551234567", rule: mexico))
        XCTAssertFalse(AccountPhoneInput.isComplete("55123456a8", rule: mexico))
        XCTAssertEqual(AccountPhoneInput.fullAccount(localNumber: "5512345678", rule: mexico), "525512345678")
        XCTAssertEqual(AccountPhoneInput.displayPrefix(rule: mexico), "+52")
    }

    func testUsesPhoneInputModeMatrix() {
        XCTAssertFalse(AccountPhoneInput.usesPhoneInput(rule: nil, mode: .login, usesOtherAccount: false))
        XCTAssertFalse(AccountPhoneInput.usesPhoneInput(rule: nil, mode: .register, usesOtherAccount: false))
        XCTAssertTrue(AccountPhoneInput.usesPhoneInput(rule: mexico, mode: .login, usesOtherAccount: false))
        XCTAssertFalse(AccountPhoneInput.usesPhoneInput(rule: mexico, mode: .login, usesOtherAccount: true))
        XCTAssertTrue(AccountPhoneInput.usesPhoneInput(rule: mexico, mode: .register, usesOtherAccount: true))
    }

    // MARK: 表单状态机

    func testRuleAbsentKeepsPlainAccountInputAndSubmitsTypedAccount() async {
        let api = RecordingAuthAPI()
        let model = makeModel(api: api)
        await model.refreshAccountPhoneRule { GeneralSettings(appName: "A") }

        XCTAssertNil(model.accountPhoneRule)
        XCTAssertFalse(model.usesPhoneAccountInput)
        model.updatePhoneLocalNumber("5512345678")
        XCTAssertEqual(model.phoneLocalNumber, "", "规则未生效时不接受手机号输入")

        model.accountName = "bear"
        model.password = "secret1"
        await model.submit()
        let logins = await api.loginUsernames
        XCTAssertEqual(logins, ["bear"])
    }

    func testFetchFailureKeepsCurrentState() async {
        let model = makeModel(api: RecordingAuthAPI())
        await model.refreshAccountPhoneRule { throw NetworkFailure(kind: .unknown, message: "offline") }
        XCTAssertNil(model.accountPhoneRule)

        model.applyAccountPhoneRule(mexico)
        await model.refreshAccountPhoneRule { throw NetworkFailure(kind: .unknown, message: "offline") }
        XCTAssertEqual(model.accountPhoneRule, mexico)

        // 成功但未下发字段：回到普通账号输入。
        await model.refreshAccountPhoneRule { GeneralSettings() }
        XCTAssertNil(model.accountPhoneRule)
        XCTAssertFalse(model.usesPhoneAccountInput)
    }

    func testRegisterWithRuleSubmitsCountryCodePlusLocalNumber() async {
        let api = RecordingAuthAPI()
        let model = makeModel(api: api)
        await model.refreshAccountPhoneRule { GeneralSettings(accountPhoneRule: self.mexico) }
        model.toggleMode()
        XCTAssertTrue(model.usesPhoneAccountInput)

        model.accountName = "ignored"
        model.updatePhoneLocalNumber("55-1234-5678 99")
        XCTAssertEqual(model.phoneLocalNumber, "5512345678")
        model.password = "secret1"
        model.passwordConfirmation = "secret1"
        await model.submit()

        XCTAssertNil(model.errorMessage)
        let registers = await api.registerUsernames
        let logins = await api.loginUsernames
        XCTAssertEqual(registers, ["525512345678"])
        XCTAssertEqual(logins, ["525512345678"])
    }

    func testRegisterWithShortPhoneShowsHintAndDoesNotSend() async {
        let api = RecordingAuthAPI()
        let model = makeModel(api: api)
        model.applyAccountPhoneRule(mexico)
        model.toggleMode()
        model.updatePhoneLocalNumber("551234")
        model.password = "secret1"
        model.passwordConfirmation = "secret1"

        await model.submit()

        XCTAssertEqual(model.errorMessage, RedCodeL10n.format("auth_phone_length_hint", 10))
        XCTAssertFalse(RedCodeL10n.format("auth_phone_length_hint", 10, language: .english).contains("%"))
        let registers = await api.registerUsernames
        XCTAssertEqual(registers, [])

        // 继续输入后提示清除。
        model.updatePhoneLocalNumber("5512345")
        XCTAssertNil(model.errorMessage)
    }

    func testLoginDefaultsToPhoneAndCanSwitchToOtherAccountAndBack() async {
        let api = RecordingAuthAPI()
        let model = makeModel(api: api)
        model.applyAccountPhoneRule(mexico)
        XCTAssertTrue(model.usesPhoneAccountInput)

        // 手机号登录：位数不足不发请求。
        model.password = "secret1"
        model.updatePhoneLocalNumber("55")
        await model.submit()
        XCTAssertEqual(model.errorMessage, RedCodeL10n.format("auth_phone_length_hint", 10))
        var logins = await api.loginUsernames
        XCTAssertEqual(logins, [])

        // 切到“其他账号”：提交普通账号，不再校验手机号位数。
        model.toggleOtherAccountLogin()
        XCTAssertTrue(model.usesOtherAccountLogin)
        XCTAssertFalse(model.usesPhoneAccountInput)
        XCTAssertNil(model.errorMessage)
        model.accountName = "legacy_user"
        XCTAssertEqual(model.submittedAccountName, "legacy_user")

        // 切回手机号：之前输入的号码保留。
        model.toggleOtherAccountLogin()
        XCTAssertTrue(model.usesPhoneAccountInput)
        model.updatePhoneLocalNumber("5512345678")
        await model.submit()
        logins = await api.loginUsernames
        XCTAssertEqual(logins, ["525512345678"])
    }

    func testOtherAccountLoginSubmitsPlainAccount() async {
        let api = RecordingAuthAPI()
        let model = makeModel(api: api)
        model.applyAccountPhoneRule(mexico)
        model.toggleOtherAccountLogin()
        model.accountName = "legacy_user"
        model.password = "secret1"

        await model.submit()

        XCTAssertNil(model.errorMessage)
        let logins = await api.loginUsernames
        XCTAssertEqual(logins, ["legacy_user"])
    }

    func testToggleOtherAccountIsIgnoredWithoutRuleOrInRegister() {
        let model = makeModel(api: RecordingAuthAPI())
        model.toggleOtherAccountLogin()
        XCTAssertFalse(model.usesOtherAccountLogin)

        model.applyAccountPhoneRule(mexico)
        model.toggleMode()
        model.toggleOtherAccountLogin()
        XCTAssertFalse(model.usesOtherAccountLogin)
        XCTAssertTrue(model.usesPhoneAccountInput)
    }

    func testResetAndRuleRemovalClearPhoneState() {
        let model = makeModel(api: RecordingAuthAPI())
        model.applyAccountPhoneRule(mexico)
        model.updatePhoneLocalNumber("5512345678")
        model.toggleOtherAccountLogin()

        model.reset()
        XCTAssertEqual(model.phoneLocalNumber, "")
        XCTAssertFalse(model.usesOtherAccountLogin)
        XCTAssertEqual(model.accountPhoneRule, mexico, "退出登录后规则仍有效")

        model.updatePhoneLocalNumber("5512345678")
        model.applyAccountPhoneRule(nil)
        XCTAssertEqual(model.phoneLocalNumber, "")
        XCTAssertFalse(model.usesPhoneAccountInput)

        // 不可用的规则按未生效处理。
        model.applyAccountPhoneRule(AccountPhoneRule(countryCode: "+52", localLength: 10))
        XCTAssertNil(model.accountPhoneRule)
    }

    func testNewCopyIsLocalizedAndNotChineseOutsideZhHans() {
        for key in ["auth_phone_number", "auth_phone_length_hint", "auth_use_other_account", "auth_use_phone_login"] {
            for language in [AppLanguage.english, .spanish] {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key)
                XCTAssertFalse(RedCodeUserText.containsCJK(value), "\(language) \(key)")
            }
        }
    }

    private func makeModel(api: RecordingAuthAPI) -> AuthEntryModel {
        let store = KeyValueAuthSessionStore(keyValueStore: InMemoryKeyValueStore())
        let auth = AuthController(api: api, sessionStore: store)
        return AuthEntryModel(authController: auth, termsStore: PhoneRuleTermsStore())
    }
}

private final class PhoneRuleTermsStore: TermsAcceptanceStore, @unchecked Sendable {
    var hasAcceptedTerms = true
}

private actor RecordingAuthAPI: AuthAPIService {
    private(set) var registerUsernames: [String] = []
    private(set) var loginUsernames: [String] = []

    func register(username: String, password: String, nickname: String?) async throws -> AuthUser {
        registerUsernames.append(username)
        return AuthUser(id: "u1", username: username, nickname: nickname)
    }

    func login(username: String, password: String) async throws -> AuthSession {
        loginUsernames.append(username)
        return AuthSession(token: "tok", user: AuthUser(id: "u1", username: username))
    }

    func currentUser(token: String) async throws -> AuthUser { AuthUser(id: "u1", username: "bear") }

    func refresh(refreshToken: String) async throws -> AuthSession {
        AuthSession(token: "tok", user: AuthUser(id: "u1", username: "bear"))
    }

    func updateProfile(token: String, nickname: String?, avatarURL: String?, avatarObjectKey: String?) async throws -> AuthUser {
        AuthUser(id: "u1", username: "bear")
    }

    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}

    func resetPasswordWithSMS(token: String, phone: String, code: String, newPassword: String) async throws -> ResetPasswordWithSMSResponse {
        ResetPasswordWithSMSResponse(success: true, message: "ok")
    }
}
