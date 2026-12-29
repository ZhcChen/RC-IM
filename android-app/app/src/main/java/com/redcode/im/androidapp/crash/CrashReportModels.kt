package com.redcode.im.androidapp.crash

import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json

/**
 * 崩溃记录 DTO（U4），字段与 api/src/handlers/client_telemetry.rs 的
 * `CrashReportRequest` 一一对应，直接作为上报请求体。
 */
@Serializable
data class CrashRecord(
    /** 崩溃发生时间（UTC，ISO-8601），可选 */
    val occurred_at: String? = null,
    /** App 版本标识，"版本名 (版本号)"，如 "2.0.16 (17)"（必填） */
    val app_version: String,
    /** 设备型号（Build.MANUFACTURER + Build.MODEL） */
    val device_model: String? = null,
    /** Android SDK 版本号（Build.VERSION.SDK_INT） */
    val android_sdk: Int? = null,
    /** 崩溃线程名 */
    val thread_name: String? = null,
    /** 异常类型（必填） */
    val exception_class: String,
    /** 异常消息 */
    val exception_message: String? = null,
    /** 异常堆栈（必填，截断至 ≤64KB） */
    val stack: String,
    /** 崩溃前最近的应用日志行（换行拼接，≤64KB），可选 */
    val log_lines: String? = null,
    /** 崩溃时所在页面/路由（可选） */
    val current_page: String? = null,
    /** 媒体查看路径活跃时的消息 key（可选） */
    val media_message_key: String? = null,
)

/** 崩溃链路共用的 JSON 配置：容忍未知键，null 字段不上送（对应服务端 serde(default)）。 */
object CrashReportJson {
    val json: Json =
        Json {
            ignoreUnknownKeys = true
            encodeDefaults = false
        }
}
