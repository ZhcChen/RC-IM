package com.redcode.im.androidapp.persistence

import androidx.room.ColumnInfo
import androidx.room.Entity
import androidx.room.PrimaryKey

/**
 * 017 每房间的序号同步状态（v17 新增）。
 *
 * [syncedSeq]：连续已同步序号——本地已拿到（或服务端确认为本人不可见的合法空号）的 1..syncedSeq 全部序号。
 * [gapTo]：积压超过阈值时只加载了最新一页，序号 1..gapTo 之间的消息本地没有（缺口边界）；上滑历史时按序号从 gapTo 向下补回，
 * 补完后为 null。没有缺口为 null。
 */
@Entity(tableName = "room_sync_state")
data class RoomSyncStateEntity(
    @PrimaryKey val roomId: String,
    @ColumnInfo(name = "synced_seq") val syncedSeq: Long,
    @ColumnInfo(name = "gap_to") val gapTo: Long? = null,
)
