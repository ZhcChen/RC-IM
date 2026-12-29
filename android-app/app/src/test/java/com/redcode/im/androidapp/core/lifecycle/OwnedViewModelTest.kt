package com.redcode.im.androidapp.core.lifecycle

import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.isActive
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class OwnedViewModelTest {
    private class SampleViewModel : ViewModel() {
        var cleared = false

        override fun onCleared() {
            cleared = true
            super.onCleared()
        }

        fun isScopeActive(): Boolean = viewModelScope.isActive
    }

    @Test
    fun clearInvokesOnClearedAndCancelsViewModelScope() {
        val holder = OwnedViewModelHolder(SampleViewModel::class.java) { SampleViewModel() }
        assertFalse(holder.viewModel.cleared)
        assertTrue(holder.viewModel.isScopeActive())

        holder.clear()

        assertTrue(holder.viewModel.cleared)
        assertFalse(holder.viewModel.isScopeActive())
    }
}
