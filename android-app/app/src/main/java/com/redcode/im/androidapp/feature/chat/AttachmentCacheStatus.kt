package com.redcode.im.androidapp.feature.chat

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R

/**
 * attachmentCacheStatus 里保存的是内部哨兵值（缓存中/缓存失败/已缓存或本地路径），
 * 只能用于比较，不得直接渲染；显示时经此函数映射为本地化资源。
 */
internal const val ATTACHMENT_CACHE_STATUS_CACHING = "缓存中"
internal const val ATTACHMENT_CACHE_STATUS_FAILED = "缓存失败"

/** 返回哨兵对应的状态文案资源；非"缓存中/缓存失败"（含已缓存、本地路径、null）返回 null。 */
@StringRes
internal fun attachmentCacheStatusLabelRes(status: String?): Int? = when (status) {
    ATTACHMENT_CACHE_STATUS_CACHING -> R.string.caching
    ATTACHMENT_CACHE_STATUS_FAILED -> R.string.cache_failed
    else -> null
}
