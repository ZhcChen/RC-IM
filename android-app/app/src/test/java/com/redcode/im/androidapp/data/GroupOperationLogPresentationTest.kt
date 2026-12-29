package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.rooms.BackendGroupOperationLog
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class GroupOperationLogPresentationTest {
    @Test
    fun preservesHistoricalRuleNameAndTargetFromBackendFields() {
        val log = Json.decodeFromString<BackendGroupOperationLog>("""{"id":"log","room_id":"room","operator_id":"owner","target_user_id":"member","operation_type":"update_rule","operation_data":{"rule_id":"rule-1","title":"旧规则名称"}}""").toDomain()
        assertEquals("rule-1", log.ruleId)
        assertEquals("旧规则名称", log.ruleTitle)
        assertEquals("member", log.targetUserId)
    }

    @Test
    fun ignoresMalformedOrUnrelatedRulePayloads() {
        for (payload in listOf("null", "[]", "42", "\"text\"", "{}", "{\"rule_id\":42,\"title\":null}")) {
            val log = BackendGroupOperationLog("log", "room", "owner", operationType = "create_rule", operationData = Json.parseToJsonElement(payload)).toDomain()
            assertNull(log.ruleId)
            assertNull(log.ruleTitle)
        }
        val unrelated = BackendGroupOperationLog("log", "room", "owner", operationType = "mute_member", operationData = Json.parseToJsonElement("""{"rule_id":"wrong","title":"wrong"}""")).toDomain()
        assertNull(unrelated.ruleId)
        assertNull(unrelated.ruleTitle)
    }
}
