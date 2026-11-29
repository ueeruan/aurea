package com.aurea.aurea.config

import android.app.Application
import android.content.Context
import android.content.ContextWrapper
import android.content.SharedPreferences
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaTheme
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

class BetaMigrationDeviceTest {
    @get:Rule val compose = createComposeRule()

    @Test fun backupAndStoreStayReachableBeforeAndAfterTheSingleEditingWindow() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        check(context.packageName.endsWith(".uitest"))
        val preferencesName = "beta-migration-instrumentation"
        val preferences = context.getSharedPreferences(preferencesName, Context.MODE_PRIVATE)
        check(preferences.edit().clear().commit())
        val fixture = object : ContextWrapper(context) {
            override fun getSharedPreferences(name: String?, mode: Int): SharedPreferences = preferences
        }
        val policy = checkNotNull(BetaMigrationConfig.validated(BetaMigrationConfig.ID, 600))
        val session = mutableStateOf(BetaMigrationSession(fixture))
        lateinit var store: EditorStore
        var ready = false
        var backups = 0
        try {
            compose.setContent {
                store = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
                ready = true
                AureaTheme {
                    val current = session.value
                    val status = checkNotNull(rememberBetaMigrationStatus(current, policy))
                    if (status.phase == BetaMigrationPhase.Active) {
                        BetaMigrationBanner(status, store, onBackup = { backups++ })
                    } else {
                        UpdateGateScreen(null, store, onBackup = { backups++ }, migration = status.phase,
                            onStartMigration = { assertTrue(current.begin(policy)) })
                    }
                }
            }
            compose.waitUntil(30_000) { ready && store.engineReady }
            compose.onNodeWithTag("betaMigration.screen").assertIsDisplayed()
            compose.onNodeWithTag("betaMigration.store").assertIsDisplayed()
            compose.onNodeWithTag("betaMigration.backup").assertIsEnabled().performClick()
            compose.onNodeWithTag("betaMigration.start").performClick()
            compose.onNodeWithTag("betaMigration.screen").assertDoesNotExist()
            compose.onNodeWithTag("betaMigration.timer").assertIsDisplayed()
            compose.onNodeWithTag("betaMigration.backup").performClick()
            compose.runOnIdle {
                val reopened = BetaMigrationSession(fixture)
                assertEquals(session.value.start, reopened.start)
                assertEquals(BetaMigrationPhase.Active, reopened.status(policy)?.phase)
                assertFalse(reopened.begin(policy))
                reopened.finish()
                session.value = reopened
            }
            compose.onNodeWithTag("betaMigration.start").assertDoesNotExist()
            compose.onNodeWithTag("betaMigration.timer").assertDoesNotExist()
            compose.onNodeWithTag("betaMigration.store").assertIsDisplayed()
            compose.onNodeWithTag("betaMigration.backup").assertIsEnabled().performClick()
            compose.runOnIdle { assertEquals(3, backups) }
        } finally {
            context.deleteSharedPreferences(preferencesName)
        }
    }
}
