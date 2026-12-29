package com.redcode.im.androidapp.update

/**
 * 版本比较：以 build_number 对比应用 versionCode 为准；任一侧缺失（<=0）时回退到
 * versionName 的点分数字比较；无法判断一律返回 false（不更新、不降级）。
 */
object VersionComparator {
    fun isNewer(
        remoteBuildNumber: Long,
        remoteVersionName: String?,
        localVersionCode: Long,
        localVersionName: String?,
    ): Boolean {
        if (remoteBuildNumber > 0 && localVersionCode > 0) {
            return remoteBuildNumber > localVersionCode
        }
        val remote = parseName(remoteVersionName) ?: return false
        val local = parseName(localVersionName) ?: return false
        val size = maxOf(remote.size, local.size)
        for (index in 0 until size) {
            val r = remote.getOrElse(index) { 0L }
            val l = local.getOrElse(index) { 0L }
            if (r != l) return r > l
        }
        return false
    }

    /** "v2.0.89-beta" -> [2, 0, 89]；任一段没有前导数字则视为无法解析。 */
    internal fun parseName(name: String?): List<Long>? {
        val text = name?.trim()?.removePrefix("v")?.removePrefix("V")?.takeIf { it.isNotEmpty() } ?: return null
        val core = text.substringBefore('-').substringBefore('+')
        val numbers =
            core.split('.').map { segment ->
                val digits = segment.takeWhile { it.isDigit() }
                if (digits.isEmpty()) return null
                digits.toLongOrNull() ?: return null
            }
        return numbers.takeIf { it.isNotEmpty() }
    }
}
