package com.redcode.im.androidapp.core.lifecycle

import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.remember
import androidx.lifecycle.ViewModel
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.ViewModelStore

/**
 * 在组合作用域内持有 [ViewModel]，离开组合或 key 变更时调用 [ViewModelStore.clear]，
 * 触发 `onCleared()`（取消 `viewModelScope` 并释放挂载资源）。
 */
internal class OwnedViewModelHolder<T : ViewModel>(
    viewModelClass: Class<T>,
    factory: () -> T,
) {
    private val store = ViewModelStore()
    val viewModel: T =
        ViewModelProvider(
            store,
            object : ViewModelProvider.Factory {
                @Suppress("UNCHECKED_CAST")
                override fun <VM : ViewModel> create(modelClass: Class<VM>): VM = factory() as VM
            },
        )["owned", viewModelClass]

    fun clear() {
        store.clear()
    }
}

@Composable
internal inline fun <reified T : ViewModel> rememberOwnedViewModel(
    vararg keys: Any?,
    noinline factory: () -> T,
): T {
    val holder = remember(*keys) { OwnedViewModelHolder(T::class.java, factory) }
    DisposableEffect(holder) {
        onDispose(holder::clear)
    }
    return holder.viewModel
}

@Composable
internal inline fun <reified T : ViewModel> rememberOwnedOptionalViewModel(
    vararg keys: Any?,
    noinline factory: () -> T?,
): T? {
    val holder = remember(*keys) { factory()?.let { instance -> OwnedViewModelHolder(T::class.java) { instance } } }
    DisposableEffect(holder) {
        onDispose { holder?.clear() }
    }
    return holder?.viewModel
}
