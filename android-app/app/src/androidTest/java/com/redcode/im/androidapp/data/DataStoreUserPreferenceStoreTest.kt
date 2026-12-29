package com.redcode.im.androidapp.data

import android.content.Context
import androidx.datastore.core.DataStore
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import androidx.datastore.preferences.core.Preferences
import androidx.test.core.app.ApplicationProvider
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.redcode.im.androidapp.core.model.ChatRoomPreferences
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore
import java.io.File
import java.util.UUID
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.After
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class DataStoreUserPreferenceStoreTest {
    private val context: Context = ApplicationProvider.getApplicationContext()
    private lateinit var fixtureFile: File
    private lateinit var fixtureJob: Job
    private lateinit var fixtureDataStore: DataStore<Preferences>

    @Before
    fun setUp() {
        fixtureFile = File(context.cacheDir, "redcode-preferences-test-${UUID.randomUUID()}.preferences_pb")
        fixtureJob = SupervisorJob()
        fixtureDataStore =
            PreferenceDataStoreFactory.create(
                scope = CoroutineScope(Dispatchers.IO + fixtureJob),
                produceFile = { fixtureFile },
            )
    }

    @After
    fun tearDown() {
        runBlocking { fixtureJob.cancelAndJoin() }
        fixtureFile.delete()
    }

    @Test
    fun setAcceptedTerms_persistsBooleanPreference() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)

            store.setAcceptedTerms(false)
            assertEquals(false, store.acceptedTerms.first())

            store.setAcceptedTerms(true)
            assertEquals(true, store.acceptedTerms.first())
        }

    @Test
    fun appLanguage_persistsSelectionAndFollowsSystemForInvalidValue() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)

            store.setAppLanguage(AppLanguage.Russian)
            assertEquals(AppLanguage.Russian, store.appLanguage.first())

            store.setRawAppLanguageForTesting("unsupported")
            assertEquals(AppLanguage.FollowSystem, store.appLanguage.first())
        }

    @Test
    fun chatPreferences_persistPerRoom() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)
            val roomA = "room-a-${System.nanoTime()}"
            val roomB = "room-b-${System.nanoTime()}"

            store.setChatPreferences(
                roomA,
                ChatRoomPreferences(
                    backgroundKey = "warm",
                    fontScale = 1.2f,
                    enterToSend = true,
                    autoDownloadMedia = true,
                ),
            )

            assertEquals("warm", store.chatPreferences(roomA).first().backgroundKey)
            assertEquals(1.2f, store.chatPreferences(roomA).first().fontScale, 0.001f)
            assertEquals(true, store.chatPreferences(roomA).first().enterToSend)
            assertEquals(true, store.chatPreferences(roomA).first().autoDownloadMedia)
            assertEquals(ChatRoomPreferences(), store.chatPreferences(roomB).first())
        }

    @Test
    fun chatPreferences_normalizeInvalidValuesBeforePersisting() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)
            val roomId = "room-normalized-${System.nanoTime()}"

            store.setChatPreferences(
                roomId,
                ChatRoomPreferences(backgroundKey = "unknown", fontScale = 9.9f),
            )

            val preferences = store.chatPreferences(roomId).first()
            assertEquals(ChatRoomPreferences.DEFAULT_BACKGROUND_KEY, preferences.backgroundKey)
            assertEquals(ChatRoomPreferences.MAX_FONT_SCALE, preferences.fontScale, 0.001f)
        }

    @Test
    fun chatPreferences_corruptJsonFallsBackToDefault() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)
            val roomId = "room-corrupt-${System.nanoTime()}"

            store.setRawChatPreferencesForTesting(roomId, "{not-json")

            assertEquals(ChatRoomPreferences(), store.chatPreferences(roomId).first())
        }

    @Test
    fun chatPreferences_updateMergesConcurrentChanges() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)
            val roomId = "room-update-${System.nanoTime()}"
            store.setChatPreferences(roomId, ChatRoomPreferences(backgroundKey = "warm"))

            val enterJob =
                launch {
                    store.updateChatPreferences(roomId) { it.copy(enterToSend = true) }
                }
            val autoDownloadJob =
                launch {
                    store.updateChatPreferences(roomId) { it.copy(autoDownloadMedia = true) }
                }
            enterJob.join()
            autoDownloadJob.join()

            val preferences = store.chatPreferences(roomId).first()
            assertEquals("warm", preferences.backgroundKey)
            assertEquals(true, preferences.enterToSend)
            assertEquals(true, preferences.autoDownloadMedia)
        }

    @Test
    fun chatPreferences_specialRoomIdsDoNotCollide() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)
            val suffix = System.nanoTime()
            val roomWithSlash = "room/$suffix"
            val roomWithoutSlash = "room$suffix"

            store.setChatPreferences(roomWithSlash, ChatRoomPreferences(backgroundKey = "warm"))
            store.setChatPreferences(roomWithoutSlash, ChatRoomPreferences(backgroundKey = "blue"))

            assertEquals("warm", store.chatPreferences(roomWithSlash).first().backgroundKey)
            assertEquals("blue", store.chatPreferences(roomWithoutSlash).first().backgroundKey)
        }

    @Test
    fun notifications_persistPreferencesAndCorruptJsonFallsBackToDefault() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)

            store.setNotifications(
                NotificationPreferences(
                    mentions = false,
                    summaries = false,
                    fileAlerts = true,
                ),
            )

            assertEquals(
                NotificationPreferences(mentions = false, summaries = false, fileAlerts = true),
                store.notifications.first(),
            )

            store.setRawNotificationsForTesting("{not-json")
            assertEquals(NotificationPreferences(), store.notifications.first())
        }

    @Test
    fun privacy_persistPreferencesAndCorruptJsonFallsBackToDefault() =
        runTest {
            val store = DataStoreUserPreferenceStore(fixtureDataStore)

            store.setPrivacy(
                PrivacyPreferences(
                    readReceipt = false,
                    typingStatus = false,
                    autoDownloadMedia = true,
                ),
            )

            assertEquals(
                PrivacyPreferences(readReceipt = false, typingStatus = false, autoDownloadMedia = true),
                store.privacy.first(),
            )

            store.setRawPrivacyForTesting("{not-json")
            assertEquals(PrivacyPreferences(), store.privacy.first())
        }
}
