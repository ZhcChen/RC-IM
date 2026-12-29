package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.feature.contacts.ContactsViewModel
import kotlin.coroutines.Continuation
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException
import kotlin.coroutines.suspendCoroutine
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ContactsSearchRecoveryTest {
    @get:Rule val mainDispatcherRule = MainDispatcherRule()

    @Test fun lateOldResponseCannotReplaceNewResult() = runTest {
        val repository = ControlledSearchRepository()
        val model = ContactsViewModel(repository)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { model.uiState.collect() }
        runCurrent()

        model.onQueryChange("old")
        advanceTimeBy(300)
        runCurrent()
        model.onQueryChange("new")
        advanceTimeBy(300)
        runCurrent()
        assertEquals(listOf("old", "new"), repository.queries)

        repository.succeed("new")
        runCurrent()
        assertEquals(listOf("new"), model.uiState.value.searchResults.map { it.userId })
        repository.succeed("old")
        runCurrent()
        assertEquals("new", model.uiState.value.query)
        assertEquals(listOf("new"), model.uiState.value.searchResults.map { it.userId })
        assertFalse(model.uiState.value.isSearching)
        assertNull(model.uiState.value.errorMessage)
    }

    @Test fun staleFailureDoesNotEndNewSearchOrExposeOldError() = runTest {
        val repository = ControlledSearchRepository()
        val model = ContactsViewModel(repository)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { model.uiState.collect() }
        runCurrent()
        model.onQueryChange("old")
        model.search()
        runCurrent()
        model.onQueryChange("new")
        model.search()
        runCurrent()

        repository.fail("old")
        runCurrent()
        assertTrue(model.uiState.value.isSearching)
        assertNull(model.uiState.value.errorMessage)
        repository.succeed("new")
        runCurrent()
        assertEquals(listOf("new"), model.uiState.value.searchResults.map { it.userId })
        assertFalse(model.uiState.value.isSearching)
    }

    @Test fun clearingQueryCancelsDebounceAndIgnoresInflightResponse() = runTest {
        val repository = ControlledSearchRepository()
        val model = ContactsViewModel(repository)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { model.uiState.collect() }
        runCurrent()
        model.onQueryChange("debounced")
        model.onQueryChange("")
        advanceTimeBy(300)
        runCurrent()
        assertTrue(repository.queries.isEmpty())
        assertFalse(model.uiState.value.isSearching)

        model.onQueryChange("completed")
        model.search()
        runCurrent()
        repository.succeed("completed")
        runCurrent()
        assertTrue(model.uiState.value.searchResults.isNotEmpty())
        model.onQueryChange("")
        runCurrent()
        assertTrue(model.uiState.value.searchResults.isEmpty())
        assertFalse(model.uiState.value.isSearching)

        model.onQueryChange("inflight")
        model.search()
        runCurrent()
        model.onQueryChange("")
        runCurrent()
        assertEquals("", model.uiState.value.query)
        assertTrue(model.uiState.value.searchResults.isEmpty())
        assertFalse(model.uiState.value.isSearching)
        repository.succeed("inflight")
        runCurrent()
        assertTrue(model.uiState.value.searchResults.isEmpty())
        assertFalse(model.uiState.value.isSearching)
        assertNull(model.uiState.value.errorMessage)
    }

    @Test fun failedSearchCanRetryImmediatelyWithoutChangingQuery() = runTest {
        val repository = ControlledSearchRepository()
        val model = ContactsViewModel(repository)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { model.uiState.collect() }
        runCurrent()
        model.onQueryChange("retry")
        model.search()
        runCurrent()
        repository.fail("retry")
        runCurrent()
        assertEquals("offline", model.uiState.value.errorMessage)
        assertFalse(model.uiState.value.isSearching)

        model.search()
        runCurrent()
        assertEquals(listOf("retry", "retry"), repository.queries)
        assertTrue(model.uiState.value.isSearching)
        assertNull(model.uiState.value.errorMessage)
        repository.succeed("retry")
        runCurrent()
        assertEquals(listOf("retry"), model.uiState.value.searchResults.map { it.userId })
        assertFalse(model.uiState.value.isSearching)
        assertNull(model.uiState.value.errorMessage)
    }

    private class ControlledSearchRepository : ContactsRepository {
        override val contacts = flowOf(emptyList<Contact>())
        val queries = mutableListOf<String>()
        private val pending = mutableMapOf<String, Continuation<List<Contact>>>()

        // Deliberately ignores cancellation to reproduce a late callback from a transport.
        override suspend fun search(query: String): List<Contact> = suspendCoroutine { continuation ->
            queries += query
            check(query !in pending)
            pending[query] = continuation
        }

        override suspend fun addLocalContact(contact: Contact) = Unit

        fun succeed(query: String) {
            pending.remove(query)!!.resume(listOf(Contact(query, query, query)))
        }

        fun fail(query: String) {
            pending.remove(query)!!.resumeWithException(IllegalStateException("offline"))
        }
    }
}
