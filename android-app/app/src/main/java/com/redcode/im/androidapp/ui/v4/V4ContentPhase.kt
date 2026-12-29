package com.redcode.im.androidapp.ui.v4

/** 列表 / 详情页的内容状态（011 T031 全局空 / 错 / 加载态，口径同 iOS `V4ContentPhase`）。 */
sealed interface V4ContentPhase {
    data object Loading : V4ContentPhase

    data class Error(val message: String) : V4ContentPhase

    data object Empty : V4ContentPhase

    data object Content : V4ContentPhase

    companion object {
        /**
         * - 有内容：始终显示内容（刷新失败由页面另行提示，不清空已有内容）；
         * - 无内容且正在加载：加载态；
         * - 无内容且有错误：错误态；
         * - 无内容、无错误：加载过显示空态，还没加载过（首次进入）显示加载态。
         */
        fun resolve(isLoading: Boolean, hasLoaded: Boolean, errorMessage: String?, isEmpty: Boolean): V4ContentPhase =
            when {
                !isEmpty -> Content
                isLoading -> Loading
                !errorMessage.isNullOrBlank() -> Error(errorMessage)
                hasLoaded -> Empty
                else -> Loading
            }
    }
}
