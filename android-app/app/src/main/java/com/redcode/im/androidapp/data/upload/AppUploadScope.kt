package com.redcode.im.androidapp.data.upload

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob

/**
 * 应用级上传作用域：附件上传脱离聊天页 ViewModel 的生命周期，离开聊天页不会中断；
 * 仅用户在气泡上取消、账号切换或进程被系统回收时才会终止。
 */
object AppUploadScope {
    val scope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
}
