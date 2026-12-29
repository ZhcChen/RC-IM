package com.redcode.im.androidapp.core.model

data class VersionInfo(
    val id: String,
    val version: String,
    val buildNumber: Int,
    val channel: String,
    val releaseNotes: String? = null,
    val mandatory: Boolean = false,
    val fileSize: Long? = null,
)
