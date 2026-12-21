package com.aurea.aurea.home

import android.app.Application
import android.graphics.Bitmap
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.graphics.toPixelMap
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.LifecycleRegistry
import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.test.platform.app.InstrumentationRegistry
import com.aurea.aurea.effects.PLUGIN_HOME_TAB
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaPalette
import com.aurea.aurea.ui.theme.AureaTheme
import com.aurea.aurea.ui.theme.CupertinoGlyph
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import java.io.File

/**
 * Navegação da Home, incluindo a conta, os ajustes e a folha "Novo projeto".
 */
class HomeNavigationTest {
    @get:Rule val compose = createComposeRule()

    private fun freshHome() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        check(context.packageName.endsWith(".uitest"))
        context.getSharedPreferences("aurea.releaseNotes", android.content.Context.MODE_PRIVATE).edit()
            .putString("read", "${com.aurea.aurea.BuildConfig.VERSION_NAME}:${com.aurea.aurea.BuildConfig.VERSION_CODE}").commit()
        // D5: sem aba gravada = primeira abertura.
        context.getSharedPreferences("aurea.home", android.content.Context.MODE_PRIVATE).edit()
            .remove(HomeViewModel.KEY_TAB).commit()
    }

    @Test fun appWithoutSessionOpensStartAndOptionalLoginCanBeClosed() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        freshHome()
        com.aurea.aurea.captions.KeyVault(context).apply {
            remove("conta_token")
            remove("conta_email")
        }
        compose.setContent {
            val store: EditorStore = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            com.aurea.aurea.ui.AureaApp(store)
        }
        // 20/12/2026: a primeira abertura é em Projetos (o Início virou Projetos).
        compose.onNodeWithTag("home.projects").assertIsSelected()
        compose.onNodeWithTag("conta.email").assertDoesNotExist()
        // Sem login, o avatar abre a tela de entrar (P0-4).
        compose.onNodeWithTag("home.account").performClick()
        compose.onNodeWithTag("conta.email").assertIsDisplayed()
        compose.onNodeWithTag("conta.fechar").performClick()
        compose.onNodeWithTag("conta.email").assertDoesNotExist()
        // Sem login, Modelos pede para entrar (nada de rede).
        compose.onNodeWithTag("home.models").performClick()
        compose.onNodeWithTag("home.models").assertIsSelected()
        compose.onNodeWithTag("models.signIn").assertIsDisplayed()
        compose.onNodeWithTag("home.projects").performClick()
        compose.onNodeWithTag("home.projects").assertIsSelected()
        compose.onNodeWithTag("home.create").performClick()
        compose.onNodeWithTag("newProject.sheet").assertIsDisplayed()
    }

    @Test fun narrowDockDistributesVisibleActionsEvenlyWithLargeText() {
        val picked = mutableListOf<Int>()
        var created = 0
        val showPlugin = mutableStateOf(false)
        compose.setContent {
            val density = LocalDensity.current
            CompositionLocalProvider(LocalDensity provides Density(density.density, 1.5f)) {
                AureaTheme {
                    Box(Modifier.width(320.dp).testTag("dockBounds")) {
                        HomeDock(HomeViewModel.PROJECTS_TAB, { picked += it }, { created++ },
                            pluginTab = if (showPlugin.value) "Plugins" to CupertinoGlyph.RectangleStack else null)
                    }
                }
            }
        }
        val tags = listOf("home.projects", "home.community", "home.create", "home.models", "home.profile")
        compose.onNodeWithTag("home.presets").assertDoesNotExist()
        compose.onNodeWithTag("home.start").assertDoesNotExist()
        compose.onNodeWithTag("home.pluginsTab").assertDoesNotExist()
        fun verifySlots(visible: List<String>) {
            val bounds = visible.map {
                compose.onNodeWithTag(it).assertHeightIsAtLeast(48.dp).assertWidthIsAtLeast(48.dp)
                    .fetchSemanticsNode().boundsInRoot
            }
            val parent = compose.onNodeWithTag("dockBounds").fetchSemanticsNode().boundsInRoot
            val first = bounds.first().center.x
            val last = bounds.last().center.x
            val spacing = (last - first) / (bounds.size - 1)
            assertEquals(parent.center.x, (first + last) * 0.5f, 1.5f)
            bounds.forEachIndexed { index, rect -> assertEquals(first + index * spacing, rect.center.x, 1.5f) }
            bounds.zipWithNext().forEach { (a, b) -> assertTrue(a.right <= b.left + 1f) }
        }
        verifySlots(tags)
        compose.onNodeWithTag("home.projects").assertIsSelected()
        tags.forEach { compose.onNodeWithTag(it).performClick() }
        compose.runOnIdle {
            assertEquals(listOf(HomeViewModel.PROJECTS_TAB, HomeViewModel.COMMUNITY_TAB, HomeViewModel.MODELS_TAB,
                HomeViewModel.PROFILE_TAB), picked)
            assertEquals(1, created)
            showPlugin.value = true
        }
        verifySlots(tags + "home.pluginsTab")
        compose.onNodeWithTag("home.pluginsTab").performClick()
        compose.runOnIdle { assertEquals(PLUGIN_HOME_TAB, picked.last()) }
    }

    @Test fun homeStartsInStartRemembersTheLastTabAndCreateOpensTheSheet() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        freshHome()
        compose.setContent {
            val store: EditorStore = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { HomeScreen(store) }
        }
        // 20/12/2026: abre em Projetos, com a pílula da Lixeira; Modelos é lembrada como última aba.
        compose.onNodeWithTag("home.projects").assertIsSelected()
        compose.onNodeWithTag("home.projects.subtab.trash").assertExists()
        compose.onNodeWithTag("home.profile").assertExists()
        compose.onNodeWithTag("home.models").performClick()
        compose.runOnIdle {
            val saved = context.getSharedPreferences("aurea.home", android.content.Context.MODE_PRIVATE).getInt(HomeViewModel.KEY_TAB, -1)
            assertEquals(HomeViewModel.MODELS_TAB, saved)
        }
        compose.onNodeWithTag("home.projects").performClick()
        compose.onNodeWithTag("home.projects").assertIsSelected()
        compose.runOnIdle {
            val saved = context.getSharedPreferences("aurea.home", android.content.Context.MODE_PRIVATE).getInt(HomeViewModel.KEY_TAB, -1)
            assertEquals(HomeViewModel.PROJECTS_TAB, saved)
        }
        compose.onNodeWithTag("home.projects.subtab.projects").assertIsSelected()
        val file = File(context.getExternalFilesDir(null), "home-omega.png")
        compose.waitForIdle()
        val screenshot = InstrumentationRegistry.getInstrumentation().uiAutomation.takeScreenshot()
        try { file.outputStream().use { assertTrue(screenshot.compress(Bitmap.CompressFormat.PNG, 100, it)) } }
        finally { screenshot.recycle() }
        InstrumentationRegistry.getInstrumentation().uiAutomation.executeShellCommand(
            "cp '${file.absolutePath}' /sdcard/Download/aurea-home-omega.png").close()
        compose.onNodeWithTag("home.create").performClick()
        compose.onNodeWithTag("newProject.sheet").assertIsDisplayed()
        compose.onNodeWithTag("newProject.uiMode.composition").assertIsSelected()
        compose.onNodeWithTag("newProject.cancel").performClick()
        compose.waitUntil(3_000) { compose.onAllNodesWithTag("newProject.sheet").fetchSemanticsNodes().isEmpty() }
    }

    @Test fun settingsOrganizeProjectActionsAndOpenTheBundledPluginGuide() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        freshHome()
        compose.setContent {
            val store: EditorStore = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            AureaTheme { HomeScreen(store) }
        }
        compose.onNodeWithTag("home.drawer.title").assertIsNotDisplayed()
        compose.onNodeWithTag("home.menu").performClick()
        compose.waitUntil(3_000) { runCatching { compose.onNodeWithTag("home.drawer.title").assertIsDisplayed() }.isSuccess }
        compose.onNodeWithTag("home.drawer.hyper").assertIsDisplayed()
        compose.onNodeWithTag("home.drawer.area.projects").performClick()
        compose.onNodeWithTag("home.drawer.importMedia").assertIsDisplayed()
        compose.onNodeWithTag("home.drawer.importProject").assertIsDisplayed()
        compose.onNodeWithTag("home.drawer.area.help").performClick()
        compose.onNodeWithTag("home.drawer.discord").assertIsDisplayed()
        compose.onNodeWithTag("home.drawer.pluginGuide").performClick()
        val firstChapter = "settings.pluginGuide.chapter.0"
        compose.waitUntil(5_000) { compose.onAllNodesWithTag(firstChapter).fetchSemanticsNodes().isNotEmpty() }
        compose.onNodeWithTag(firstChapter).performClick()
        compose.onNodeWithTag(firstChapter).assertDoesNotExist()
        compose.onNodeWithTag("settings.header.close").performClick()
        compose.onNodeWithTag(firstChapter).assertIsDisplayed()
    }

    @Test fun oldAureaThemeDisplaysOriginalColorsAndRestoresSelection() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        freshHome()
        val preferences = context.getSharedPreferences("aurea.home", android.content.Context.MODE_PRIVATE)
        val previousId = preferences.getString(HomeViewModel.KEY_THEME, null)
        val previousPalette = compose.runOnUiThread { AureaColors.palette }
        try {
            preferences.edit().putString(HomeViewModel.KEY_THEME, AureaPalette.Amoled.id).commit()
            compose.runOnUiThread { HomeViewModel.loadTheme(context) }
            compose.setContent {
                val store: EditorStore = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
                AureaTheme { HomeScreen(store) }
            }
            compose.onNodeWithTag("home.menu").performClick()
            compose.waitUntil(3_000) { runCatching { compose.onNodeWithTag("home.drawer.title").assertIsDisplayed() }.isSuccess }
            val oldAurea = hasContentDescription("Old Aurea")
            compose.onNode(hasAnyAncestor(hasTestTag("home.drawer")) and
                SemanticsMatcher.keyIsDefined(SemanticsActions.ScrollToIndex)).performScrollToNode(oldAurea)
            val theme = compose.onNode(oldAurea)
            theme.assertIsDisplayed().assertIsNotSelected().performClick().assertIsSelected()

            val graphite = 0xFF12151A.toInt()
            val lime = 0xFFB8FF3D.toInt()
            val pixels = theme.captureToImage().toPixelMap()
            var hasGraphite = false
            var hasLime = false
            for (y in 0 until pixels.height) {
                for (x in 0 until pixels.width) {
                    when (pixels[x, y].toArgb()) {
                        graphite -> hasGraphite = true
                        lime -> hasLime = true
                    }
                    if (hasGraphite && hasLime) break
                }
                if (hasGraphite && hasLime) break
            }
            assertTrue("The theme swatch must render both graphite and lime", hasGraphite && hasLime)
            compose.runOnIdle {
                assertEquals("old_aurea", preferences.getString(HomeViewModel.KEY_THEME, null))
                AureaColors.palette = AureaPalette.Amoled
                HomeViewModel.loadTheme(context)
                assertEquals(lime, AureaColors.Accent.toArgb())
                assertEquals(0xFF171C23.toInt(), AureaColors.EditorTopBar.toArgb())
            }
            theme.assertIsSelected()
            val screenshot = instrumentation.uiAutomation.takeScreenshot()
            try {
                File(context.filesDir, "ui-old-aurea-theme.png").outputStream().use {
                    assertTrue(screenshot.compress(Bitmap.CompressFormat.PNG, 100, it))
                }
            } finally { screenshot.recycle() }
        } finally {
            val edit = preferences.edit()
            if (previousId == null) edit.remove(HomeViewModel.KEY_THEME) else edit.putString(HomeViewModel.KEY_THEME, previousId)
            edit.commit()
            compose.runOnUiThread { AureaColors.palette = previousPalette }
        }
    }

    @Test fun returningToHomeClosesSettingsDrawerAndKeepsTheCurrentTab() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        freshHome()
        val owner = object : LifecycleOwner {
            val registry = LifecycleRegistry(this)
            override val lifecycle: Lifecycle get() = registry
        }
        compose.runOnUiThread { owner.registry.currentState = Lifecycle.State.RESUMED }
        compose.setContent {
            val store: EditorStore = viewModel(factory = ViewModelProvider.AndroidViewModelFactory.getInstance(context.applicationContext as Application))
            CompositionLocalProvider(LocalLifecycleOwner provides owner) {
                AureaTheme { HomeScreen(store) }
            }
        }
        compose.onNodeWithTag("home.projects").performClick()
        compose.onNodeWithTag("home.drawer").assertDoesNotExist()
        compose.onNodeWithTag("home.menu").performClick()
        compose.onNodeWithTag("home.drawer").assertIsDisplayed()

        compose.runOnIdle {
            owner.registry.handleLifecycleEvent(Lifecycle.Event.ON_PAUSE)
            owner.registry.handleLifecycleEvent(Lifecycle.Event.ON_RESUME)
        }
        compose.onNodeWithTag("home.drawer").assertDoesNotExist()
        compose.onNodeWithTag("home.projects").assertIsSelected()
        compose.onNodeWithTag("home.topBar").performTouchInput {
            swipe(Offset(width * .25f, center.y), Offset(width * .85f, center.y))
        }
        compose.onNodeWithTag("home.drawer.title").assertIsDisplayed()
        compose.onNodeWithTag("home.drawer").performTouchInput {
            swipe(Offset(width * .85f, height * .15f), Offset(width * .15f, height * .15f))
        }
        compose.onNodeWithTag("home.drawer").assertDoesNotExist()
    }

    @Test fun oldReadMarkerShowsInstalledReleaseNotesAndDismissalStoresCurrentEdition() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        check(context.packageName.endsWith(".uitest"))
        val preferences = context.getSharedPreferences("aurea.releaseNotes", android.content.Context.MODE_PRIVATE)
        preferences.edit().putString("read", "0.0.5:2123-1").commit()
        compose.setContent { AureaTheme { ReleaseNotesEntry() } }
        val version = "Aurea ${com.aurea.aurea.BuildConfig.VERSION_NAME.removeSuffix("-uitest")} (${com.aurea.aurea.BuildConfig.VERSION_CODE})"
        compose.onNodeWithText(version, substring = true).assertIsDisplayed()
        val screenshot = instrumentation.uiAutomation.takeScreenshot()
        try {
            File(context.getExternalFilesDir(null), "beta008-release-notes.png").outputStream().use {
                assertTrue(screenshot.compress(Bitmap.CompressFormat.PNG, 100, it))
            }
        } finally { screenshot.recycle() }
        compose.onNodeWithTag("releaseNotes.close").performClick()
        compose.runOnIdle {
            assertEquals("${com.aurea.aurea.BuildConfig.VERSION_NAME}:${com.aurea.aurea.BuildConfig.VERSION_CODE}", preferences.getString("read", null))
        }
        compose.onNodeWithText(version, substring = true).assertDoesNotExist()
        compose.onNodeWithTag("home.releaseNotes").performClick()
        compose.onNodeWithText(version, substring = true).assertIsDisplayed()
    }
}
