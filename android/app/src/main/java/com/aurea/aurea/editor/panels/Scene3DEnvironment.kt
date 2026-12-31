package com.aurea.aurea.editor.panels

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaActionSheet
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.ds.SheetAction
import com.aurea.aurea.ui.ds.LocalAmParams
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// AMBIENTE 3D (refeito em 16/12/2026 a pedido do dono: "tá tudo bagunçado,
// ninguém consegue usar"). Cinco abas, uma pergunta em cada uma, sem sanfona:
//
//   Prontos   — cartões com a foto do ambiente; um toque muda luz, chão e clima.
//   Luz       — de onde vem a luz (cartões) e três réguas.
//   Chão      — o tipo de chão (cartões) e só os ajustes que valem para ele.
//   Efeitos   — névoa, brilho, sombra nos cantos, raios: liga e ajusta ali mesmo.
//   Qualidade — nitidez e o tom da imagem.
//
// A regra mora no motor (EngineSceneMood.cpp, scene3d/SceneMood.hpp). Par do
// iOS: Scene3DPanels.swift. O Aurea PC usa as mesmas abas empilhadas
// (`Environment3DTab` e `Render3DTab`).
// =============================================================================

/** Ambientes prontos, na ordem do motor (scene3d::scene_mood; 0 = padrão). */
private val SceneMoods = listOf(
    R.string.s3d_mood_0, R.string.s3d_mood_1, R.string.s3d_mood_2, R.string.s3d_mood_3, R.string.s3d_mood_4,
    R.string.s3d_mood_5, R.string.s3d_mood_6, R.string.s3d_mood_7, R.string.s3d_mood_8, R.string.s3d_mood_9,
)

/** A ordem dos cartões: os ambientes primeiro, o padrão (voltar ao começo) por último. */
private val SceneMoodOrder = (1..9).toList() + 0

/** Estúdios da fonte de luz, na ordem dos ids do motor (StudioEnvironment.hpp). */
private val EnvStudios = listOf(
    R.string.scene031_light_neutral, R.string.scene_dark, R.string.scene_product, R.string.scene_sky, R.string.scene_chrome,
    R.string.s3d_light_photo_studio,
)

/** Operadores de tone map do 3D, na ordem do motor (0 PBR Neutral … 5 ACES). */
private val EnvToneMaps = listOf(
    R.string.scene031_tonemap_neutral, R.string.scene031_tonemap_agx, R.string.scene031_tonemap_agx_punchy,
    R.string.scene031_tonemap_agx_golden, R.string.scene031_tonemap_uchimura, R.string.scene031_tonemap_aces,
)

private val EnvQualities = listOf(R.string.scene_auto, R.string.scene_low, R.string.scene_medium, R.string.scene_high, R.string.scene_ultra)

/** Tipos de chão, na ordem do motor (scene3d::FloorLook). */
private val EnvFloors = listOf(R.string.s3d_floor_none, R.string.s3d_floor_shadow, R.string.s3d_floor_matte, R.string.s3d_floor_mirror, R.string.s3d_floor_wet)

private const val SET_MOOD = 30
private const val SET_FLOOR_LOOK = 31
private const val AT_MOOD = 29
private const val AT_FLOOR_LOOK = 30

private val HdrMimes = arrayOf("image/vnd.radiance", "image/x-exr", "application/zip", "application/octet-stream", "*/*")

/** Os ajustes da cena do motor e a escrita de um deles (um passo de desfazer). */
@Composable
private fun rememberSceneSettings(store: EditorStore): Pair<FloatArray, (Int, Float) -> Unit> {
    val revision = store.sceneSettingsRevision
    var settings by remember(revision) { mutableStateOf(store.sceneSettings()) }
    val change: (Int, Float) -> Unit = { index, value -> store.setSceneSetting(index, value); settings = store.sceneSettings() }
    return settings to change
}

private enum class SceneVfxSetting(val parameter: Int) {
    ContactStrength(0), HeightFog(1), FogFalloffHeight(2), FogBaseHeight(3),
}

@Composable
private fun rememberSceneVfxSettings(store: EditorStore): Pair<FloatArray, (SceneVfxSetting, Float) -> Unit> {
    val revision = store.sceneSettingsRevision
    var settings by remember(store, revision) { mutableStateOf(store.scene3dVfxSettings()) }
    val change: (SceneVfxSetting, Float) -> Unit = { setting, value ->
        store.setScene3dVfxSetting(setting.parameter, value)
        settings = store.scene3dVfxSettings()
    }
    return settings to change
}

/** Aurea PC: o mundo inteiro numa coluna (o painel de lá não tem as abas). */
@Composable
internal fun Environment3DTab(env: PanelEnv) {
    SceneMoodTab(env)
    KitBlock { KitTitle(stringResource(R.string.s3d_tab_light)) }
    SceneLightTab(env)
    KitBlock { KitTitle(stringResource(R.string.s3d_tab_floor)) }
    SceneFloorTab(env)
}

/** Aurea PC: os efeitos e a qualidade numa coluna. */
@Composable
internal fun Render3DTab(env: PanelEnv) {
    SceneEffectsTab(env)
    SceneQualityTab(env)
}

@Composable
private fun KitBlock(content: @Composable ColumnScope.() -> Unit) =
    Column(Modifier.fillMaxWidth().padding(horizontal = kitSide(12.dp)), content = content)

/** Uma aba de um assunto só: um cartão no fluxo novo, o bloco solto fora dele. */
@Composable
private fun SceneCardBlock(title: Int, tag: String, content: @Composable ColumnScope.() -> Unit) {
    // A linha "Chão" que abriu isto já é o título.
    if (com.aurea.aurea.ui.ds.LocalAureaMin.current && tag == "env3d.floor") { Column(Modifier.fillMaxWidth(), content = content); return }
    if (LocalAmParams.current) AmCard(stringResource(title), tag = tag, content = content) else KitBlock(content)
}

/** PRONTOS: um toque muda a luz, o chão e o clima juntos (um passo de desfazer). */
@Composable
internal fun SceneMoodTab(env: PanelEnv) {
    val store = env.store
    val (settings, change) = rememberSceneSettings(store)
    val now = settings.getOrNull(AT_MOOD)?.toInt() ?: -1
    KitBlock {
        val moods: @Composable () -> Unit = {
            SceneCardGrid(SceneMoodOrder) { i, modifier ->
                SceneCardTile(stringResource(SceneMoods[i]), rememberSceneCard(store, SCENE_CARD_MOOD, i), now == i, "env3d.mood.$i", modifier) {
                    change(SET_MOOD, i.toFloat())
                }
            }
            SceneBackgroundSwitch(store)
        }
        if (LocalAmParams.current) AmCard(stringResource(R.string.s3d_tab_moods), tag = "env3d.moods") { moods() }
        else {
            Spacer(Modifier.height(6.dp))
            KitHint(stringResource(R.string.s3d_moods_hint))
            moods()
        }
    }
}

/** O panorama da luz aparece atrás da cena (senão ele só ilumina e reflete). */
@Composable
private fun SceneBackgroundSwitch(store: EditorStore) {
    val on = (store.environment.getOrNull(3) ?: 0f) > .5f
    EnvToggle(stringResource(R.string.s3d_show_background), on, "env3d.background") { store.setEnvironmentBackground(it) }
}

/** LUZ: de onde ela vem e quanto. Uma fonte por vez (escolher um estúdio tira a imagem 360°). */
@Composable
internal fun SceneLightTab(env: PanelEnv) {
    val store = env.store
    val e by remember(store) { derivedStateOf { store.environment } }
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? -> if (uri != null) store.importHdri(uri) }
    val (settings, change) = rememberSceneSettings(store)
    if (settings.size < 8) return
    val hdr = e[0] >= 0.5f
    SceneCardBlock(R.string.s3d_tab_light, "env3d.light") {
        SceneCardRow {
            EnvStudios.forEachIndexed { i, label ->
                val on = !hdr && settings[0].toInt() == i
                SceneCardTile(stringResource(label), rememberSceneCard(store, SCENE_CARD_LIGHT, i), on, "panel3d.light.$i", Modifier.width(SceneCardWidth)) {
                    if (!on) change(0, i.toFloat())
                }
            }
            // Acesa, toca de novo para trocar a imagem.
            SceneCardTile(stringResource(R.string.s3d_light_yours), null, hdr, "panel3d.light.hdr", Modifier.width(SceneCardWidth), CupertinoGlyph.Photo) { pick.launch(HdrMimes) }
        }
        EnvValueRow(env, stringResource(R.string.panel_intensidade), e[1] * 100f, 1f, 0f, 400f, "%", 100f, "ambiente") {
            store.setEnvironment(it / 100f, store.environment[2])
        }
        EnvValueRow(env, stringResource(R.string.pn_env_rotate_light), e[2], 1f, -360f, 360f, "°", 0f, "ambiente") {
            store.setEnvironment(store.environment[1], it)
        }
        EnvValueRow(env, stringResource(R.string.s3d_brightness), settings[4] * 100f, 1f, 1f, 400f, "%", 100f, "exposicao 3D") { change(4, it / 100f) }
        SceneBackgroundSwitch(store)
    }
}

/** CHÃO: o tipo num cartão; embaixo, só o que vale para ele. */
@Composable
internal fun SceneFloorTab(env: PanelEnv) {
    val store = env.store
    val (settings, change) = rememberSceneSettings(store)
    if (settings.size <= AT_FLOOR_LOOK) return
    val look = settings[AT_FLOOR_LOOK].toInt()
    SceneCardBlock(R.string.s3d_tab_floor, "env3d.floor") {
        SceneCardRow {
            EnvFloors.forEachIndexed { i, label ->
                SceneCardTile(stringResource(label), rememberSceneCard(store, SCENE_CARD_FLOOR, i), look == i, "panel3d.floor.$i", Modifier.width(SceneCardWidth)) {
                    if (look != i) change(SET_FLOOR_LOOK, i.toFloat())
                }
            }
        }
        if (look == 0) {
            KitHint(stringResource(R.string.s3d_floor_none_hint))
            return@SceneCardBlock
        }
        if (look >= 2) {
            EnvColorRow(env, stringResource(R.string.fxl_floor_color), settings, change, 20, 18, "env3d.floor.color", "cor do chao")
            EnvValueRow(env, stringResource(R.string.fx027_reflection), settings[24] * 100f, 1f, 0f, 100f, "%", 50f, "chao 3D") { change(22, it / 100f) }
            EnvValueRow(env, stringResource(R.string.s3d_floor_blur), settings[23] * 100f, 1f, 0f, 100f, "%", 35f, "chao 3D") { change(21, it / 100f) }
        }
        if (look == 4) {
            EnvValueRow(env, stringResource(R.string.s3d_floor_water), settings[18] * 100f, 1f, 1f, 100f, "%", 60f, "chao molhado") { change(16, it / 100f) }
            EnvValueRow(env, stringResource(R.string.scene052_puddle_size), settings[19], 10f, 20f, 2000f, "px", 260f, "chao molhado") { change(17, it) }
        }
        EnvValueRow(env, stringResource(R.string.env3d_floor_contact), settings[25] * 100f, 1f, 0f, 100f, "%", 80f, "chao 3D") { change(23, it / 100f) }
        EnvValueRow(env, stringResource(R.string.s3d_floor_size), settings[26], .5f, 1f, 100f, "", 6f, "chao 3D", decimals = 1) { change(24, it) }
    }
}

/** EFEITOS: cada um liga no interruptor e mostra os ajustes ali mesmo. */
@Composable
internal fun SceneEffectsTab(env: PanelEnv) {
    val store = env.store
    val (settings, change) = rememberSceneSettings(store)
    if (settings.size < 29) return
    KitBlock {
        Spacer(Modifier.height(kitSide(4.dp)))
        SceneSwitchBlock(stringResource(R.string.s3d_fx_fog), stringResource(R.string.s3d_fx_fog_hint), settings[9] > 0.5f, "env3d.fog",
            { change(9, if (it) 1f else 0f) }) { SceneFogControls(env, settings, change) }
        SceneSwitchBlock(stringResource(R.string.s3d_fx_glow), stringResource(R.string.s3d_fx_glow_hint), settings[5] > 0.5f, "env3d.bloom",
            { change(5, if (it) 1f else 0f) }) {
            EnvValueRow(env, stringResource(R.string.ui3d_bloom_strength), settings[6] * 100f, 1f, 0f, 400f, "%", 60f, "bloom 3D") { change(6, it / 100f) }
            EnvValueRow(env, stringResource(R.string.s3d_fx_glow_from), settings[7] * 100f, 1f, 0f, 400f, "%", 125f, "bloom 3D") { change(7, it / 100f) }
        }
        SceneSwitchBlock(stringResource(R.string.s3d_fx_corners), stringResource(R.string.s3d_fx_corners_hint), settings[15] > 0.5f, "env3d.ao",
            { change(13, if (it) 1f else 0f) }) {
            EnvValueRow(env, stringResource(R.string.scene051_ao_strength), settings[16] * 100f, 5f, 0f, 300f, "%", 100f, "oclusao 3D") { change(14, it / 100f) }
            EnvValueRow(env, stringResource(R.string.scene051_ao_radius), settings[17] * 100f, .5f, 2f, 20f, "%", 7f, "oclusao 3D") { change(15, it / 100f) }
            val (vfx, changeVfx) = rememberSceneVfxSettings(store)
            val contact = SceneVfxSetting.ContactStrength
            vfx.getOrNull(contact.parameter)?.let { value ->
                EnvValueRow(env, stringResource(R.string.scene3d_vfx_contact_strength), value * 100f, 1f, 0f, 200f, "%", 100f, "sombras de contato") {
                    changeVfx(contact, it / 100f)
                }
            }
        }
        // Traçado de raios (beta): ligado começa no Médio; o aparelho com pouca memória fica nele (motor).
        val rays = settings[27].toInt().coerceIn(0, 2)
        SceneSwitchBlock(stringResource(R.string.s3d_fx_rays), stringResource(R.string.s3d_fx_rays_hint), rays > 0, "env3d.rt",
            { change(28, if (it) 1f else 0f) }) {
            if (LocalAmParams.current) AmChoiceRow(stringResource(R.string.s3d_tab_quality),
                listOf(stringResource(R.string.f2_rt_medium), stringResource(R.string.f2_rt_high)), rays - 1, "env3d.rt.mode") { if (rays != it + 1) change(28, it + 1f) }
            else EnvChoices {
                listOf(1 to R.string.f2_rt_medium, 2 to R.string.f2_rt_high).forEach { (mode, label) ->
                    val name = stringResource(label)
                    EnvChoice(name, rays == mode, "env3d.rt.$mode", description = stringResource(R.string.f2_rt_mode_a11y, name)) { if (rays != mode) change(28, mode.toFloat()) }
                }
            }
            EnvValueRow(env, stringResource(R.string.f2_rt_gi), settings[28] * 100f, 5f, 0f, 200f, "%", 100f, "tracado de raios 3D") { change(29, it / 100f) }
        }
        if (LocalAmParams.current) AmCard(stringResource(R.string.s3d_fx_particles), tag = "env3d.particles") {
            listOf(100 to R.string.scene3d_vfx_snow, 101 to R.string.scene3d_vfx_surface_spray).forEach { (preset, label) ->
                AmNavRow(CupertinoGlyph.Plus, stringResource(label), "env3d.vfx.$preset") { if (store.addParticles(preset) >= 0) env.onOpenPanel(EditorPanel.Particles) }
            }
        } else KitTitle(stringResource(R.string.s3d_fx_particles))
        if (!LocalAmParams.current) Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            listOf(100 to R.string.scene3d_vfx_snow, 101 to R.string.scene3d_vfx_surface_spray).forEach { (preset, label) ->
                EnvButton(stringResource(label), "env3d.vfx.$preset") { if (store.addParticles(preset) >= 0) env.onOpenPanel(EditorPanel.Particles) }
            }
        }
    }
}

/** QUALIDADE: nitidez da cena e o tom da imagem. */
@Composable
internal fun SceneQualityTab(env: PanelEnv) {
    val (settings, change) = rememberSceneSettings(env.store)
    if (settings.size < 8) return
    if (LocalAmParams.current) {
        AmCard(stringResource(R.string.s3d_tab_quality), tag = "env3d.quality") {
            AmChoiceRow(stringResource(R.string.s3d_sharpness), EnvQualities.map { stringResource(it) }, settings[2].toInt(), "env3d.quality") { change(2, it.toFloat()) }
            AmChoiceRow(stringResource(R.string.s3d_tone), EnvToneMaps.map { stringResource(it) }, settings[3].toInt(), "env3d.tonemap") { change(3, it.toFloat()) }
        }
        return
    }
    KitBlock {
        KitTitle(stringResource(R.string.s3d_sharpness))
        EnvChoices {
            EnvQualities.forEachIndexed { i, label ->
                val on = settings[2].toInt() == i
                EnvChoice(stringResource(label), on, "env3d.quality.$i") { if (!on) change(2, i.toFloat()) }
            }
        }
        KitHint(stringResource(R.string.s3d_sharpness_hint))
        KitTitle(stringResource(R.string.s3d_tone))
        EnvChoices {
            EnvToneMaps.forEachIndexed { i, label ->
                val on = settings[3].toInt() == i
                EnvChoice(stringResource(label), on, "env3d.tonemap.$i") { if (!on) change(3, i.toFloat()) }
            }
        }
        KitHint(stringResource(R.string.s3d_tone_hint))
    }
}

/**
 * 0.4.6: a NÉVOA da cena (volumétrica, com raios de luz) na aba Névoa da câmera:
 * é a névoa que a câmera vê, o mesmo ajuste dos Efeitos do ambiente.
 */
@Composable
internal fun SceneFogSection(env: PanelEnv) {
    val (settings, change) = rememberSceneSettings(env.store)
    if (settings.size < 15) return
    KitBlock {
        SceneSwitchBlock(stringResource(R.string.s3d_fx_fog), stringResource(R.string.s3d_fx_fog_hint), settings[9] > 0.5f, "env3d.fog",
            { change(9, if (it) 1f else 0f) }) { SceneFogControls(env, settings, change) }
    }
}

@Composable
private fun SceneFogControls(env: PanelEnv, settings: FloatArray, change: (Int, Float) -> Unit) {
    // Densidade em "por 10 mil px": 6 = névoa leve, 30 = cerração.
    EnvValueRow(env, stringResource(R.string.scene046_fog_density), settings[10] * 10000f, 0.5f, 0f, 200f, "", 6f, "neblina 3D", decimals = 1) { change(10, it / 10000f) }
    EnvValueRow(env, stringResource(R.string.scene046_fog_rays), settings[11] * 100f, 5f, 0f, 800f, "%", 100f, "neblina 3D") { change(11, it / 100f) }
    // 1.2.0 (relatório #22): a cor da neblina (antes fixa no cinza-azulado).
    EnvColorRow(env, stringResource(R.string.fxl_fog_color), settings, change, 12, 25, "env3d.fog.color", "cor da neblina")
    SceneFogHeightControls(env)
}

@Composable
private fun SceneFogHeightControls(env: PanelEnv) {
    val (settings, change) = rememberSceneVfxSettings(env.store)
    val base = SceneVfxSetting.FogBaseHeight
    if (settings.size <= base.parameter) return
    val heightFog = SceneVfxSetting.HeightFog
    val enabled = settings[heightFog.parameter] > .5f
    EnvToggle(stringResource(R.string.scene3d_vfx_fog_height), enabled, "env3d.vfx.fogHeight") {
        change(heightFog, if (it) 1f else 0f)
    }
    if (!enabled) return
    val falloff = SceneVfxSetting.FogFalloffHeight
    EnvValueRow(env, stringResource(R.string.scene3d_vfx_fog_thickness), settings[falloff.parameter], .1f, .1f, 50f, "m", 3f, "nevoa por altura", decimals = 1) {
        change(falloff, it)
    }
    EnvValueRow(env, stringResource(R.string.scene3d_vfx_fog_base), settings[base.parameter], .1f, -50f, 50f, "m", 0f, "nevoa por altura", decimals = 1) {
        change(base, it)
    }
    if (!LocalAmParams.current) EnvHint(stringResource(R.string.scene3d_vfx_fog_base_hint))
}

/**
 * LUZ DO OBJETO (Cor 3D › Luz): a luz que ilumina e REFLETE só este objeto — a da
 * cena, um estúdio ou uma imagem 360° própria —, em cartões, com as réguas (◆)
 * quando ela é só dele. Motor: set_object_environment. Par do iOS: `ObjectLight3D`.
 */
@Composable
internal fun ObjectLightSection(env: PanelEnv) {
    val store = env.store
    androidx.compose.runtime.LaunchedEffect(store.primary) { store.refreshObjectEnvironment() }
    val e = store.objectEnvironment ?: return
    if (e.size < 5) return
    val asset = store.objectEnvironmentAsset
    val own = e[0] >= 0.5f
    // Estúdio pronto: a chave "STUD" + o número do estúdio (1..5) no lugar do asset.
    val studio = if (own && (asset and -0x100000000L) == com.aurea.aurea.state.OBJECT_STUDIO_KEY) (asset and 0xFFFFFFFFL).toInt() else 0
    val hdr = own && studio == 0 && asset != 0L
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) store.importObjectHdri(uri)
    }
    KitGroup(stringResource(R.string.m3d_obj_light), "env3d.objectLight") {
        SceneCardRow {
            SceneCardTile(stringResource(R.string.s3d_light_scene), null, !own, "panel3d.objlight.scene", Modifier.width(SceneCardWidth), CupertinoGlyph.Cube) {
                if (own) store.setObjectEnvironment(0)
            }
            for (i in 1 until EnvStudios.size) {
                SceneCardTile(stringResource(EnvStudios[i]), rememberSceneCard(store, SCENE_CARD_LIGHT, i), studio == i, "panel3d.objlight.$i", Modifier.width(SceneCardWidth)) {
                    if (studio != i) store.setObjectStudio(i)
                }
            }
            // Acesa, toca de novo para trocar a imagem.
            SceneCardTile(stringResource(R.string.s3d_light_yours), null, hdr, "panel3d.objlight.hdr", Modifier.width(SceneCardWidth), CupertinoGlyph.Photo) { pick.launch(HdrMimes) }
        }
        if (own) {
            // 1.1.6: cada régua com ◆ (TrackProperty::ObjectLight) — luz e reflexo, giro, exposição e
            // a altura da luz. O giro e a altura giram o mapa inteiro: a luz principal e os reflexos
            // andam juntos. A regra (keyframe ou valor parado) mora no motor.
            val light = remember(store.primary, store.detail, store.curveRevision, store.panelPlayhead, e) { store.queryObjectLight() }
            fun look(i: Int) = when {
                (light?.getOrNull(4 + i) ?: 0f) >= 1.5f -> com.aurea.aurea.ui.ds.KeyframeLook.KeyHere
                (light?.getOrNull(4 + i) ?: 0f) >= 0.5f -> com.aurea.aurea.ui.ds.KeyframeLook.Animated
                else -> com.aurea.aurea.ui.ds.KeyframeLook.None
            }
            fun value(i: Int, fallback: Float) = light?.getOrNull(i) ?: fallback
            EnvValueRow(env, stringResource(R.string.panel_intensidade), value(0, e[2]) * 100f, 1f, 0f, 400f, "%", 100f, "luz do objeto",
                keyframe = look(0), onKeyframe = { store.toggleObjectLightKey(0) }, keyTag = "panel3d.objlight.intensity.key") {
                store.setObjectLightParam(0, it / 100f)
            }
            EnvValueRow(env, stringResource(R.string.pn_env_rotate_light), value(1, e[3]), 1f, -360f, 360f, "°", 0f, "luz do objeto",
                keyframe = look(1), onKeyframe = { store.toggleObjectLightKey(1) }, keyTag = "panel3d.objlight.rotation.key") {
                store.setObjectLightParam(1, it)
            }
            EnvValueRow(env, stringResource(R.string.m3d_obj_light_elevation), value(3, 0f), 1f, -90f, 90f, "°", 0f, "luz do objeto",
                keyframe = look(3), onKeyframe = { store.toggleObjectLightKey(3) }, keyTag = "panel3d.objlight.elevation.key") {
                store.setObjectLightParam(3, it)
            }
            EnvValueRow(env, stringResource(R.string.s3d_brightness), value(2, e[4]) * 100f, 1f, 5f, 400f, "%", 100f, "luz do objeto",
                keyframe = look(2), onKeyframe = { store.toggleObjectLightKey(2) }, keyTag = "panel3d.objlight.exposure.key") {
                store.setObjectLightParam(2, it / 100f)
            }
        }
    }
}

/** SOMBRA do objeto: projeta e recebe. */
@Composable
internal fun ObjectShadowSection(store: EditorStore) {
    val sh by remember(store) { derivedStateOf { store.modelShadows } }
    val cur = sh ?: return
    Column(Modifier.fillMaxWidth().testTag("env3d.object")) {
        EnvToggle(stringResource(R.string.pn_t3d_cast_shadow), cur.first, "panel3d.shadow.cast") { store.setModelShadows(it, cur.second) }
        EnvToggle(stringResource(R.string.pn_t3d_receive_shadow), cur.second, "panel3d.shadow.receive") { store.setModelShadows(cur.first, it) }
    }
}

/**
 * TEXTURA do material [material] (0.3.6): a miniatura (bola do motor, com a
 * textura nova) e o que a cobre agora — o mapa do modelo, uma imagem ou uma
 * camada da timeline — com Arquivo · Timeline · Remover. [allowFile] falso na
 * forma 3D: a imagem do arquivo ela já escolhe na linha "Imagem" da parte.
 */
@Composable
internal fun MaterialTextureRow(env: PanelEnv, material: Int, fallback: Color, allowFile: Boolean = true) {
    val store = env.store
    val layer = store.primary ?: return
    val revision = store.curveRevision
    // A revisão do modelo muda a cada edição, desfazer e refazer.
    val (kind, name) = remember(layer, material, revision) { store.materialTexture(material) }
    val thumb = rememberMaterialThumb(store, layer, material, Triple(revision, kind, name))
    var choosing by remember { mutableStateOf(false) }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) store.setMaterialTextureImage(material, uri)
    }
    val value = when (kind) {
        1 -> stringResource(R.string.env3d_texture_image)
        2 -> stringResource(R.string.env3d_texture_layer_value, name.ifBlank { stringResource(R.string.env3d_layer_unnamed) })
        else -> stringResource(R.string.env3d_texture_original)
    }
    val desc = stringResource(R.string.env3d_texture_desc, material + 1)
    if (LocalAmParams.current) Column(Modifier.fillMaxWidth().testTag("panel3d.texture.$material")) {
        if (allowFile) AmNavRow(CupertinoGlyph.Photo, stringResource(R.string.env3d_texture_from_file), "panel3d.texture.file", value.takeIf { kind == 1 }) { picker.launch(arrayOf("image/*")) }
        AmNavRow(CupertinoGlyph.SquareOnSquare, stringResource(R.string.env3d_texture_from_timeline), "panel3d.texture.timeline", value.takeIf { kind == 2 }) { choosing = true }
        if (kind != 0) AmNavRow(CupertinoGlyph.Trash, stringResource(R.string.env3d_texture_remove), "panel3d.texture.remove", chevron = false) { store.clearMaterialTexture(material) }
    } else
    Column(Modifier.fillMaxWidth().padding(top = 6.dp).testTag("panel3d.texture.$material")) {
        Row(Modifier.fillMaxWidth().heightIn(min = 56.dp), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.semantics { contentDescription = "$desc: $value" }) { MaterialBall(thumb, fallback, 44.dp) }
            Spacer(Modifier.width(12.dp))
            Column(Modifier.weight(1f)) {
                Text(stringResource(R.string.env3d_texture), style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.Label,
                    fontWeight = FontWeight.W600, color = AureaColors.Text)))
                Text(value, maxLines = 1, overflow = TextOverflow.Ellipsis,
                    style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.Note, color = if (kind != 0) AureaColors.Accent else AureaColors.Muted)))
            }
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            if (allowFile) EnvButton(stringResource(R.string.env3d_texture_from_file), "panel3d.texture.file") { picker.launch(arrayOf("image/*")) }
            EnvButton(stringResource(R.string.env3d_texture_from_timeline), "panel3d.texture.timeline", on = kind == 2) { choosing = true }
            if (kind != 0) EnvButton(stringResource(R.string.env3d_texture_remove), "panel3d.texture.remove") { store.clearMaterialTexture(material) }
        }
    }
    if (choosing) {
        val options = remember(layer, revision) { store.materialTextureLayers() }
        val unnamed = stringResource(R.string.env3d_layer_unnamed)
        AureaActionSheet(
            title = stringResource(R.string.env3d_texture_layer_title),
            message = stringResource(if (options.isEmpty()) R.string.env3d_texture_no_layers else R.string.env3d_texture_layer_hint),
            actions = options.map { (id, label) ->
                SheetAction(label.ifBlank { unnamed }, tag = "panel3d.texture.layer.$id") { store.setMaterialTextureLayer(material, id) }
            },
            onDismiss = { choosing = false },
        )
    }
}

// --- Peças (medidas de PanelMetrics: título 15, rótulo 13, nota 12, chip 36/14, toque 44) ---

/**
 * Seção do painel: uma faixa de 43 dp com a seta, o título e, se a seção liga e
 * desliga, o interruptor. Tocar recolhe; os controles ficam soltos embaixo dela.
 */
@Composable
internal fun EnvSection(
    title: String,
    hint: String?,
    modifier: Modifier = Modifier,
    startOpen: Boolean = true,
    on: Boolean? = null,
    onSwitch: ((Boolean) -> Unit)? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    if (LocalAmParams.current) { AmCard(title, modifier, title, startOpen, on, onSwitch, content); return }
    var open by rememberSaveable(title) { mutableStateOf(startOpen) }
    val turn by animateFloatAsState(if (open) 90f else 0f, tween(300), label = "env.section")
    // 18/12/2026: no painel 3D, título pequeno em maiúsculas sem a faixa (Panel3DStyle.kt).
    if (Panel3DStyle.current) {
        Column(modifier.fillMaxWidth()) {
            Section3DHeader(title, open, turn, on, onSwitch) { open = !open }
            if (open && on != false) Column(Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 2.dp)) {
                if (hint != null) EnvHint(hint)
                content()
            }
        }
        return
    }
    Column(modifier.fillMaxWidth().padding(bottom = 1.dp)) {
        Row(
            Modifier.fillMaxWidth().height(43.dp).background(AureaColors.PanelFrameContent)
                .semantics(mergeDescendants = true) { heading() }
                .tocavel(shrink = 1f) { open = !open }
                .padding(horizontal = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Box(Modifier.rotate(turn)) { CupertinoIcon(CupertinoGlyph.ChevronRight, 12.dp, AureaColors.Muted) }
            Spacer(Modifier.width(10.dp))
            Text(title, modifier = Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis,
                style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = AureaColors.Text)))
            if (on != null && onSwitch != null) AureaToggle(
                checked = on,
                onCheckedChange = onSwitch,
                modifier = Modifier.semantics {
                    contentDescription = title
                    role = Role.Switch
                    toggleableState = ToggleableState(on)
                },
            )
        }
        if (open && on != false) Column(Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 6.dp)) {
            if (hint != null) EnvHint(hint)
            content()
        }
    }
}

@Composable
private fun EnvHint(text: String) {
    Row(Modifier.fillMaxWidth().padding(bottom = 4.dp)) {
        CupertinoIcon(CupertinoGlyph.InfoCircle, 14.dp, AureaColors.Muted)
        Spacer(Modifier.width(6.dp))
        Text(text, style = AureaType.Base.merge(TextStyle(fontSize = PanelMetrics.Note, lineHeight = 16.sp, color = AureaColors.Muted)))
    }
}

/** Escolhas que quebram linha (nada escondido numa fileira que rola). */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun EnvChoices(content: @Composable () -> Unit) {
    FlowRow(
        Modifier.fillMaxWidth().padding(vertical = 4.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp),
        verticalArrangement = Arrangement.spacedBy(0.dp),
    ) { content() }
}

/** Ficha de escolha: 36 de desenho, 44 de toque; "selecionado" para o leitor de tela. */
@Composable
private fun EnvChoice(label: String, on: Boolean, tag: String, description: String? = null, onClick: () -> Unit) {
    Box(
        Modifier.heightIn(min = PanelMetrics.Touch).testTag(tag)
            .semantics(mergeDescendants = true) {
                selected = on
                if (description != null) contentDescription = description
            }
            .tocavel(shrink = 1f, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Box(
            Modifier.heightIn(min = 30.dp).clip(RoundedCornerShape(5.dp))
                .background(if (on) AureaColors.AccentDim else AureaColors.Chip)
                .padding(horizontal = 10.dp),
            contentAlignment = Alignment.Center,
        ) {
            Text(label, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp,
                fontWeight = if (on) FontWeight.W600 else FontWeight.W400, color = if (on) AureaColors.Accent else AureaColors.Text)))
        }
    }
}

/** Botão de ação da seção (mesma ficha, sem estado de escolha salvo o [on]). */
@Composable
internal fun EnvButton(label: String, tag: String, on: Boolean = false, onClick: () -> Unit) =
    EnvChoice(label, on, tag, onClick = onClick)

/** Linha "rótulo · interruptor" de 44 dp (a linha toda toca). */
@Composable
internal fun EnvToggle(label: String, on: Boolean, tag: String, onChange: (Boolean) -> Unit) {
    if (LocalAmParams.current) { AmToggleRow(label, on, Modifier.testTag(tag), onChange = onChange); return }
    Row(
        Modifier.fillMaxWidth().heightIn(min = 44.dp).testTag(tag)
            .semantics(mergeDescendants = true) {}
            .tocavel(shrink = 1f) { onChange(!on) },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(label, modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp)))
        AureaToggle(checked = on, onCheckedChange = onChange)
    }
}

/**
 * 1.2.0 (relatório #22): uma cor do ambiente (chão, neblina). [first] = o R linear em
 * [settings]; [parameter] = o caso do R em setSceneSetting (G e B logo depois). O
 * seletor inteiro é um passo de desfazer (os três canais no mesmo gesto).
 */
@Composable
private fun EnvColorRow(
    env: PanelEnv, label: String, settings: FloatArray, change: (Int, Float) -> Unit, first: Int, parameter: Int, tag: String, gesture: String,
) {
    val store = env.store
    val display = com.aurea.aurea.ui.ds.engineToDisplay(floatArrayOf(settings[first], settings[first + 1], settings[first + 2], 1f))
    val open = {
        store.beginGesture(gesture)
        env.openColor(ColorRequest(display.copyOf(), onChange = { r, g, b, _ ->
            val next = com.aurea.aurea.ui.ds.displayToEngine(r, g, b, 1f)
            for (c in 0..2) change(parameter + c, next[c])
        }, onDone = { store.endGesture() }, withAlpha = false))
    }
    if (LocalAmParams.current) { AmColorRow(label, com.aurea.aurea.ui.ds.rgbaColor(display), Modifier.testTag(tag), tag) { open() }; return }
    // 18/12/2026: no painel 3D, código + bolinha (Panel3DStyle.kt).
    if (Panel3DStyle.current) {
        EnvLine(label) {
            ColorSwatch3D(com.aurea.aurea.ui.ds.rgbaColor(display), Modifier.testTag(tag).semantics { contentDescription = label }) { open() }
        }
        return
    }
    EnvLine(label) {
        com.aurea.aurea.ui.ds.ColorWell(com.aurea.aurea.ui.ds.rgbaColor(display),
            Modifier.padding(vertical = 4.dp).height(36.dp).width(52.dp).testTag(tag).semantics { contentDescription = label }) { open() }
    }
}

/** Linha "rótulo · conteúdo à direita". */
@Composable
private fun EnvLine(label: String, trailing: @Composable () -> Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min = 44.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(label, modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = if (Panel3DStyle.current) 14.sp else 13.5.sp,
            fontWeight = if (Panel3DStyle.current) FontWeight.W500 else null)))
        trailing()
    }
}

/** Linha de valor da cena/ambiente: um passo de desfazer por arrasto (quando [gesture] existe). */
@Composable
private fun EnvValueRow(
    env: PanelEnv,
    label: String,
    value: Float,
    step: Float,
    min: Float,
    max: Float,
    unit: String,
    default: Float,
    gesture: String?,
    decimals: Int = 0,
    keyframe: com.aurea.aurea.ui.ds.KeyframeLook = com.aurea.aurea.ui.ds.KeyframeLook.None,
    onKeyframe: (() -> Unit)? = null,
    keyTag: String = "",
    onValue: (Float) -> Unit,
) {
    val store = env.store
    HumanRow(
        env, label, value, step, min, max, unit, decimals, default,
        onStart = { if (gesture != null) store.beginGesture(gesture) },
        onValue = onValue,
        onEnd = { if (gesture != null) store.endGesture() },
        onCommit = { v -> if (gesture != null) store.beginGesture(gesture); onValue(v); if (gesture != null) store.endGesture() },
        keyframe = keyframe,
        onKeyframe = onKeyframe,
        keyTag = keyTag,
    )
}

// =============================================================================
// SEM CAIXAS (31/12/2026): a aba Luz com a bola e a aba Cena do painel único.
// =============================================================================

/** LUZ do objeto: arrasta-se a luz na bola; intensidade e claridade ao lado; o resto em "Mais ajustes". */
@Composable
internal fun LightMinPage(env: PanelEnv) {
    val store = env.store
    androidx.compose.runtime.LaunchedEffect(store.primary) { store.refreshObjectEnvironment() }
    val e = store.objectEnvironment?.takeIf { it.size >= 5 }
    val shadows by remember(store) { derivedStateOf { store.modelShadows } }
    val locked = store.detail?.locked == true
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? -> if (uri != null) store.importObjectHdri(uri) }
    val shadow: @Composable () -> Unit = {
        shadows?.let { cur -> EnvToggle(stringResource(R.string.amin_shadow), cur.first, "panel3d.shadow.cast") { store.setModelShadows(it, cur.second) } }
    }
    var openEnv by rememberSaveable { mutableStateOf(false) }
    var openMore by rememberSaveable { mutableStateOf(false) }
    Column(Modifier.fillMaxWidth().testTag("panel3d.lightTab")) {
        if (e != null) {
            val asset = store.objectEnvironmentAsset
            val own = e[0] >= 0.5f
            val studio = if (own && (asset and -0x100000000L) == com.aurea.aurea.state.OBJECT_STUDIO_KEY) (asset and 0xFFFFFFFFL).toInt() else 0
            val hdr = own && studio == 0 && asset != 0L
            // Mexer na luz de quem usa a da cena dá ao objeto uma luz própria (estúdio Produto), no mesmo Desfazer.
            val ensureOwn = { if ((store.objectEnvironment?.getOrNull(0) ?: 0f) < 0.5f) store.setObjectStudio(2) }
            val light = remember(store.primary, store.detail, store.curveRevision, store.panelPlayhead, e) { if (own) store.queryObjectLight() else null }
            fun look(i: Int) = when {
                (light?.getOrNull(4 + i) ?: 0f) >= 1.5f -> com.aurea.aurea.ui.ds.KeyframeLook.KeyHere
                (light?.getOrNull(4 + i) ?: 0f) >= 0.5f -> com.aurea.aurea.ui.ds.KeyframeLook.Animated
                else -> com.aurea.aurea.ui.ds.KeyframeLook.None
            }
            fun value(i: Int, still: Float) = light?.getOrNull(i) ?: still
            val rotation = if (own) value(1, e[3]) else 0f
            val elevation = if (own) value(3, 0f) else 0f
            @Composable fun row(label: Int, i: Int, shown: Float, lo: Float, hi: Float, unit: String, normal: Float, scale: Float, tag: String) =
                EnvValueRow(env, stringResource(label), shown * scale, 1f, lo, hi, unit, normal, "luz do objeto", keyframe = look(i),
                    onKeyframe = { store.beginGesture("luz do objeto"); ensureOwn(); store.toggleObjectLightKey(i); store.endGesture() }, keyTag = "panel3d.objlight.$tag.key") {
                    ensureOwn(); store.setObjectLightParam(i, it / scale)
                }
            LightMinFrame(ball = { m ->
                LightBall(rotation, elevation, own, !locked, onStart = { store.beginGesture("luz do objeto"); ensureOwn() },
                    onMove = { r, h -> store.setObjectLightParam(1, r); store.setObjectLightParam(3, h) }, onEnd = { store.endGesture() }, modifier = m)
            }) {
                row(R.string.panel_intensidade, 0, if (own) value(0, e[2]) else 1f, 0f, 400f, "%", 100f, 100f, "intensity")
                row(R.string.s3d_brightness, 2, if (own) value(2, e[4]) else 1f, 5f, 400f, "%", 100f, 100f, "exposure")
                shadow()
            }
            val now = stringResource(when { !own -> R.string.s3d_light_scene; hdr -> R.string.s3d_light_yours; else -> EnvStudios.getOrElse(studio) { R.string.s3d_light_yours } })
            com.aurea.aurea.ui.ds.MinFold(stringResource(R.string.amin_light_env), now, "panel3d.objlight", openEnv, { openEnv = it }) {
                SceneCardRow {
                    SceneCardTile(stringResource(R.string.s3d_light_scene), null, !own, "panel3d.objlight.scene", Modifier.width(SceneCardWidth), CupertinoGlyph.Cube) { if (own) store.setObjectEnvironment(0) }
                    for (i in 1 until EnvStudios.size) {
                        SceneCardTile(stringResource(EnvStudios[i]), rememberSceneCard(store, SCENE_CARD_LIGHT, i), studio == i, "panel3d.objlight.$i", Modifier.width(SceneCardWidth)) { if (studio != i) store.setObjectStudio(i) }
                    }
                    SceneCardTile(stringResource(R.string.s3d_light_yours), null, hdr, "panel3d.objlight.hdr", Modifier.width(SceneCardWidth), CupertinoGlyph.Photo) { pick.launch(HdrMimes) }
                }
            }
            com.aurea.aurea.ui.ds.MinFold(stringResource(R.string.amin_more_settings), null, "panel3d.more", openMore, { openMore = it }) {
                row(R.string.pn_env_rotate_light, 1, rotation, -360f, 360f, "°", 0f, 1f, "rotation")
                row(R.string.m3d_obj_light_elevation, 3, elevation, -90f, 90f, "°", 0f, 1f, "elevation")
                LightMinExtras(store)
            }
        } else {
            shadow()
            LightMinExtras(store)
        }
    }
}

/** Receber sombra, interior e cores sem luz: o que era do cartão "Mais". */
@Composable
private fun LightMinExtras(store: EditorStore) {
    val shadows by remember(store) { derivedStateOf { store.modelShadows } }
    shadows?.let { cur -> EnvToggle(stringResource(R.string.pn_t3d_receive_shadow), cur.second, "panel3d.shadow.receive") { store.setModelShadows(cur.first, it) } }
    LightExtraToggles(store)
}

/** A CENA: o ambiente em fotos, mostrar no fundo, o chão e o resto (luz, efeitos e qualidade) dobrados. */
@Composable
internal fun SceneMinPage(env: PanelEnv) {
    val store = env.store
    val (settings, change) = rememberSceneSettings(store)
    val now = settings.getOrNull(AT_MOOD)?.toInt() ?: -1
    val floor = settings.getOrNull(AT_FLOOR_LOOK)?.toInt() ?: 0
    val asked = Scene3DOpen.fold
    Column(Modifier.fillMaxWidth().testTag("env3d.moods")) {
        SceneCardRow {
            SceneMoodOrder.forEach { i ->
                SceneCardTile(stringResource(SceneMoods[i]), rememberSceneCard(store, SCENE_CARD_MOOD, i), now == i, "env3d.mood.$i", Modifier.width(100.dp)) { change(SET_MOOD, i.toFloat()) }
            }
        }
        val background = (store.environment.getOrNull(3) ?: 0f) > .5f
        EnvToggle(stringResource(R.string.amin_show_background), background, "env3d.background") { store.setEnvironmentBackground(it) }
        com.aurea.aurea.ui.ds.MinFold(stringResource(R.string.fxl_floor), stringResource(EnvFloors.getOrElse(floor) { EnvFloors[0] }), "env3d.floorRow", asked == Tab3D.Floor,
            { Scene3DOpen.fold = if (it) Tab3D.Floor else null }) { SceneFloorTab(env) }
        val more = asked == Tab3D.Light || asked == Tab3D.Fx || asked == Tab3D.Render
        com.aurea.aurea.ui.ds.MinFold(stringResource(R.string.amin_more_settings), stringResource(R.string.amin_more_settings_hint), "env3d.more", more,
            { Scene3DOpen.fold = if (it) Tab3D.Light else null }) {
            SceneLightTab(env)
            SceneEffectsTab(env)
            SceneQualityTab(env)
        }
    }
}
