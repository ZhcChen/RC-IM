package com.redcode.im.androidapp.ui.components

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier

/** 子页面路由标识；depth 越大表示页面层级越深。 */
data class SubpageRoute(
    val token: String,
    val depth: Int,
    val payload: Any? = null,
)

/** 读取路由负载；类型不匹配时返回 null。 */
inline fun <reified T> SubpageRoute.payloadAs(): T? = payload as? T

/**
 * 子页面切换容器：内部维护页面栈，返回时保留父页面组合状态。
 * 转场复用 [RedCodeSubpageStack] 的右进左出/左进右出与轻微淡入淡出。
 */
@Composable
fun RedCodeSubpageHost(
    route: SubpageRoute,
    modifier: Modifier = Modifier,
    /** 按路由给页面容器追加修饰（如子页自行避让系统导航栏）；默认不加。 */
    contentModifier: (SubpageRoute) -> Modifier = { Modifier },
    content: @Composable (SubpageRoute) -> Unit,
) {
    val stack = remember { mutableStateListOf<SubpageRoute>() }

    LaunchedEffect(route) {
        if (stack.isEmpty()) {
            stack.add(route)
        } else {
            val currentTop = stack.last()
            when {
                route.depth > currentTop.depth -> {
                    stack.add(route)
                }
                route.depth < currentTop.depth -> {
                    val existingIndex = stack.indexOfFirst { it.token == route.token }
                    if (existingIndex != -1) {
                        while (stack.size > existingIndex + 1) {
                            stack.removeAt(stack.lastIndex)
                        }
                    } else {
                        val baseIndex = stack.indexOfLast { it.depth < route.depth }
                        if (baseIndex == -1) {
                            stack.clear()
                            stack.add(route)
                        } else {
                            while (stack.size > baseIndex + 1) {
                                stack.removeAt(stack.lastIndex)
                            }
                            stack.add(route)
                        }
                    }
                }
                else -> {
                    stack[stack.lastIndex] = route
                }
            }
        }
    }

    RedCodeSubpageStack(
        stack = stack.toList(),
        modifier = modifier,
        contentModifier = contentModifier,
        content = content,
    )
}
