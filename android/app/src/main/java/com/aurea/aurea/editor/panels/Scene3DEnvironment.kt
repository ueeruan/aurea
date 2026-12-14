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
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// 0.3.6 (env3d) AMBIENTE 3D REFEITO. Retorno do dono: o "Environment Settings"
// estava complicado e compacto, com coisas que não eram de ambiente. Agora:
//
//   Aba Ambiente  — só o ambiente, em seções com título e respiro (medidas de
//                   PanelMetrics): Céu e fundo (estúdio ou HDRI, fundo 360°),
//                   Luz ambiente (intensidade, giro, exposição), Chão e sombra.
//   Aba Render    — qualidade, tone map e bloom: valem para a cena inteira
//                   (estavam no "Avançado" do ambiente).
//   Aba Material  — seção Objeto: projeta/recebe sombra (era do ambiente) e o
//                   interior; e a TEXTURA de cada material (arquivo ou timeline).
//
// Nada mudou no motor para o ambiente: cada controle chama o mesmo comando de
// antes. Par do iOS: Panel3DView.swift (`Environment3DTab`, `Render3DTab`,
// `MaterialTextureRow`).
// =============================================================================

/** Estúdios da fonte de luz, na ordem dos ids do motor (StudioEnvironment.hpp). */
private val EnvStudios = listOf(
    R.string.scene031_light_neutral, R.string.scene_dark, R.string.scene_product, R.string.scene_sky, R.string.scene_chrome,
    R.string.scene_photographic_studio,
)

/** Operadores de tone map do 3D, na ordem do motor (0 PBR Neutral … 5 ACES). */
private val EnvToneMaps = listOf(
    R.string.scene031_tonemap_neutral, R.string.scene031_tonemap_agx, R.string.scene031_tonemap_agx_punchy,
    R.string.scene031_tonemap_agx_golden, R.string.scene031_tonemap_uchimura, R.string.scene031_tonemap_aces,
)

private val EnvQualities = listOf(R.string.scene_auto, R.string.scene_low, R.string.scene_medium, R.string.scene_high, R.string.scene_ultra)

private val EnvFloors = listOf(R.string.scene031_floor_off, R.string.scene031_floor_visible, R.string.scene031_floor_shadow)

/** Os ajustes da cena do motor (8 valores) e a escrita de um deles (um passo de desfazer). */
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

/**
 * AMBIENTE: céu/fundo, luz ambiente e chão — nada de objeto nem de render.
 * LUZ: uma fileira de fontes exclusivas (estúdios e "Imagem HDR…"), só uma
 * acesa: a HDR quando há HDRI (ela vence o estúdio), senão o estúdio. Escolher
 * um estúdio tira o HDRI (a ponte faz numa mutação só: um toque = um passo).
 */
@Composable
internal fun Environment3DTab(env: PanelEnv) {
    val store = env.store
    val e by remember(store) { derivedStateOf { store.environment } }
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) store.importHdri(uri)
    }
    val (settings, change) = rememberSceneSettings(store)
    val ready = settings.size >= 8
    val hdr = e[0] >= 0.5f
    val launchHdr = { pick.launch(arrayOf("image/vnd.radiance", "image/x-exr", "application/zip", "application/octet-stream", "*/*")) }

    EnvSection(stringResource(R.string.env3d_section_sky), stringResource(R.string.env3d_sky_hint), Modifier.testTag("env3d.sky")) {
        EnvChoices {
            if (ready) {
                EnvStudios.forEachIndexed { i, label ->
                    val on = !hdr && settings[0].toInt() == i
                    // Tocar no estúdio já aceso não gera passo de desfazer vazio.
                    EnvChoice(stringResource(label), on, "panel3d.light.$i") { if (!on) change(0, i.toFloat()) }
                }
            }
            // Acesa, toca de novo para trocar a imagem.
            EnvChoice(stringResource(R.string.scene031_light_hdr), hdr, "panel3d.light.hdr") { launchHdr() }
        }
        if (hdr) {
            EnvLine(stringResource(R.string.env3d_hdr_image)) {
                EnvButton(stringResource(R.string.shape3d_image_change), "env3d.hdr.change") { launchHdr() }
            }
        }
        EnvToggle(stringResource(R.string.environment_background), (e.getOrNull(3) ?: 0f) > .5f, "env3d.background") {
            store.setEnvironmentBackground(it)
        }
    }

    EnvSection(stringResource(R.string.env3d_section_light), null, Modifier.testTag("env3d.light")) {
        EnvValueRow(env, stringResource(R.string.panel_intensidade), e[1] * 100f, 1f, 0f, 2000f, "%", 100f, "ambiente") {
            store.setEnvironment(it / 100f, store.environment[2])
        }
        EnvValueRow(env, stringResource(R.string.pn_env_rotate_light), e[2], 1f, -360f, 360f, "°", 0f, "ambiente") {
            store.setEnvironment(store.environment[1], it)
        }
        // Exposição: multiplicador linear (1 = 100 %). É do ambiente (claro/escuro da cena).
        if (ready) EnvValueRow(env, stringResource(R.string.scene_exposure), settings[4] * 100f, 1f, 1f, 400f, "%", 100f, "exposicao 3D") {
            change(4, it / 100f)
        }
    }

    if (ready) {
        // Chão: 0 sem chão, 1 visível, 2 só sombra (compõe sobre o 2D).
        EnvSection(stringResource(R.string.env3d_section_floor), stringResource(R.string.env3d_floor_hint), Modifier.testTag("env3d.floor")) {
            val floor = settings[1].toInt()
            // 0.4.1: "Reflective Floor" — o chão polido que espelha tudo, num toque.
            val reflective = settings.getOrNull(8)?.let { it > 0.5f } == true
            EnvChoices {
                EnvFloors.forEachIndexed { i, label ->
                    EnvChoice(stringResource(label), floor == i && !(i == 1 && reflective), "panel3d.floor.$i") {
                        if (floor != i || (i == 1 && reflective)) change(1, i.toFloat())
                    }
                }
                EnvChoice(stringResource(R.string.scene_floor_reflective), reflective, "panel3d.floor.reflective") {
                    if (!reflective) change(8, 1f)
                }
            }
            // 0.5.2: chão molhado — poças que espelham as luzes (par do Panel3DView.swift).
            if (floor >= 1 && settings.size > 19) {
                EnvValueRow(env, stringResource(R.string.scene052_floor_wet), settings[18] * 100f, 1f, 0f, 100f, "%", 0f, "chao molhado") {
                    change(16, it / 100f)
                }
                if (settings[18] > 0f) {
                    EnvValueRow(env, stringResource(R.string.scene052_puddle_size), settings[19], 10f, 20f, 2000f, "px", 260f, "chao molhado") {
                        change(17, it)
                    }
                }
            }
            // 1.2.0 (relatório #22): o chão peça por peça, partindo do preset escolhido acima
            // (Engine::set_scene_environment_component; par do Panel3DView.swift).
            if (floor >= 1 && settings.size > 26) {
                if (floor == 1) EnvColorRow(env, stringResource(R.string.fxl_floor_color), settings, change, 20, 18, "env3d.floor.color", "cor do chao")
                EnvValueRow(env, stringResource(R.string.pn_t3d_roughness), settings[23] * 100f, 1f, 0f, 100f, "%", 35f, "chao 3D") {
                    change(21, it / 100f)
                }
                EnvValueRow(env, stringResource(R.string.fx027_reflection), settings[24] * 100f, 1f, 0f, 100f, "%", 50f, "chao 3D") {
                    change(22, it / 100f)
                }
                EnvValueRow(env, stringResource(R.string.env3d_floor_contact), settings[25] * 100f, 1f, 0f, 100f, "%", 80f, "chao 3D") {
                    change(23, it / 100f)
                }
                EnvValueRow(env, stringResource(R.string.env3d_floor_fade), settings[26], .5f, 1f, 100f, "", 6f, "chao 3D", decimals = 1) {
                    change(24, it)
                }
            }
        }
    }
    Spacer(Modifier.height(16.dp))
}

/** RENDER: qualidade, tone map e bloom da cena 3D inteira (eram o "Avançado" do ambiente). */
@Composable
internal fun Render3DTab(env: PanelEnv) {
    val (settings, change) = rememberSceneSettings(env.store)
    if (settings.size < 8) return
    if (settings.size >= 29) SceneRayTracingSection(env, settings, change)
    EnvSection(stringResource(R.string.scene3d_vfx), null, Modifier.testTag("env3d.vfx")) {
        if (settings.size >= 18) SceneOcclusionSection(env, settings, change)
        SceneFogSection(env)
        SceneVfxParticlesSection(env)
    }
    EnvSection(stringResource(R.string.scene_quality), stringResource(R.string.env3d_render_hint), Modifier.testTag("env3d.quality")) {
        EnvChoices {
            EnvQualities.forEachIndexed { i, label ->
                val on = settings[2].toInt() == i
                EnvChoice(stringResource(label), on, "env3d.quality.$i") { if (!on) change(2, i.toFloat()) }
            }
        }
    }
    EnvSection(stringResource(R.string.scene_tonemap), null, Modifier.testTag("env3d.tonemap")) {
        EnvChoices {
            EnvToneMaps.forEachIndexed { i, label ->
                val on = settings[3].toInt() == i
                EnvChoice(stringResource(label), on, "env3d.tonemap.$i") { if (!on) change(3, i.toFloat()) }
            }
        }
    }
    EnvSection(stringResource(R.string.scene_bloom), null, Modifier.testTag("env3d.bloom")) {
        EnvToggle(stringResource(R.string.scene_bloom), settings[5] > 0.5f, "env3d.bloom.switch") { change(5, if (it) 1f else 0f) }
        if (settings[5] > 0.5f) {
            EnvValueRow(env, stringResource(R.string.ui3d_bloom_strength), settings[6] * 100f, 1f, 0f, 400f, "%", 60f, "bloom 3D") {
                change(6, it / 100f)
            }
            EnvValueRow(env, stringResource(R.string.scene031_bloom_threshold), settings[7], .05f, 0f, 8f, "", 1.25f, "bloom 3D", decimals = 2) {
                change(7, it)
            }
        }
    }
    Spacer(Modifier.height(16.dp))
}

private val EnvRayTracingModes = listOf(R.string.f2_rt_off, R.string.f2_rt_medium, R.string.f2_rt_high)

/**
 * 1.2.0 F2: TRAÇADO DE RAIOS (beta) da cena — Desligado (padrão, o renderizador
 * de sempre) / Médio / Alto e a força da luz que rebate. A regra mora no motor
 * (Engine::set_scene3d_raytracing: faixa, desfazer, aparelho com pouca memória
 * fica no Médio); aqui só o controle. Par do iOS (Panel3DView.renderTab).
 */
@Composable
private fun SceneRayTracingSection(env: PanelEnv, settings: FloatArray, change: (Int, Float) -> Unit) {
    val mode = settings[27].toInt().coerceIn(0, 2)
    EnvSection(stringResource(R.string.f2_rt_title), stringResource(R.string.f2_rt_hint), Modifier.testTag("env3d.rt")) {
        EnvChoices {
            EnvRayTracingModes.forEachIndexed { i, label ->
                val on = mode == i
                val name = stringResource(label)
                val spoken = stringResource(R.string.f2_rt_mode_a11y, name)
                EnvChoice(name, on, "env3d.rt.$i", description = spoken) { if (!on) change(28, i.toFloat()) }
            }
        }
        if (mode > 0) {
            EnvValueRow(env, stringResource(R.string.f2_rt_gi), settings[28] * 100f, 5f, 0f, 200f, "%", 100f, "tracado de raios 3D") {
                change(29, it / 100f)
            }
            EnvHint(stringResource(R.string.f2_rt_gi_hint))
        }
    }
}

@Composable
private fun SceneOcclusionSection(env: PanelEnv, settings: FloatArray, change: (Int, Float) -> Unit) {
    EnvSection(stringResource(R.string.scene051_ao), stringResource(R.string.scene051_ao_hint), Modifier.testTag("env3d.ao")) {
        EnvToggle(stringResource(R.string.scene051_ao), settings[15] > 0.5f, "env3d.ao.switch") { change(13, if (it) 1f else 0f) }
        if (settings[15] > 0.5f) {
            EnvValueRow(env, stringResource(R.string.scene051_ao_strength), settings[16] * 100f, 5f, 0f, 300f, "%", 100f, "oclusao 3D") {
                change(14, it / 100f)
            }
            EnvValueRow(env, stringResource(R.string.scene051_ao_radius), settings[17] * 100f, .5f, 2f, 20f, "%", 7f, "oclusao 3D") {
                change(15, it / 100f)
            }
            val (vfx, changeVfx) = rememberSceneVfxSettings(env.store)
            val contact = SceneVfxSetting.ContactStrength
            vfx.getOrNull(contact.parameter)?.let { value ->
                EnvValueRow(env, stringResource(R.string.scene3d_vfx_contact_strength), value * 100f, 1f, 0f, 200f, "%", 100f, "sombras de contato") {
                    changeVfx(contact, it / 100f)
                }
                EnvHint(stringResource(R.string.scene3d_vfx_contact_hint))
            }
        }
    }
}

@Composable
private fun SceneVfxParticlesSection(env: PanelEnv) {
    EnvSection(stringResource(R.string.scene3d_vfx_particles), stringResource(R.string.scene3d_vfx_spray_hint), Modifier.testTag("env3d.vfx.particles")) {
        EnvChoices {
            EnvButton(stringResource(R.string.scene3d_vfx_snow), "env3d.vfx.snow") {
                if (env.store.addParticles(100) >= 0) env.onOpenPanel(EditorPanel.Particles)
            }
            EnvButton(stringResource(R.string.scene3d_vfx_surface_spray), "env3d.vfx.spray") {
                if (env.store.addParticles(101) >= 0) env.onOpenPanel(EditorPanel.Particles)
            }
        }
    }
}

/**
 * 0.4.6: a NÉVOA da cena (volumétrica, com raios de luz) — no Render e também
 * na aba Névoa da câmera: é a névoa que a câmera vê, um só ajuste.
 */
@Composable
internal fun SceneFogSection(env: PanelEnv) {
    val (settings, change) = rememberSceneSettings(env.store)
    if (settings.size >= 15) EnvSection(stringResource(R.string.scene046_fog), stringResource(R.string.scene046_fog_hint), Modifier.testTag("env3d.fog")) {
        EnvToggle(stringResource(R.string.scene046_fog), settings[9] > 0.5f, "env3d.fog.switch") { change(9, if (it) 1f else 0f) }
        if (settings[9] > 0.5f) {
            // Densidade em "por 10 mil px": 6 = névoa leve, 30 = cerração.
            EnvValueRow(env, stringResource(R.string.scene046_fog_density), settings[10] * 10000f, 0.5f, 0f, 200f, "", 6f, "neblina 3D", decimals = 1) {
                change(10, it / 10000f)
            }
            EnvValueRow(env, stringResource(R.string.scene046_fog_rays), settings[11] * 100f, 5f, 0f, 800f, "%", 100f, "neblina 3D") {
                change(11, it / 100f)
            }
            // 1.2.0 (relatório #22): a cor da neblina (antes fixa no cinza-azulado).
            EnvColorRow(env, stringResource(R.string.fxl_fog_color), settings, change, 12, 25, "env3d.fog.color", "cor da neblina")
            SceneFogHeightControls(env)
        }
    }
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
    EnvHint(stringResource(R.string.scene3d_vfx_fog_base_hint))
}

/**
 * LUZ DO OBJETO (v76, aba Luz e sombra do modelo 3D): o ambiente que ilumina e
 * REFLETE só este objeto — o da cena, um estúdio pronto ou uma imagem HDR
 * própria — com a intensidade (luz e reflexo), o giro e a exposição. O motor já
 * tinha (Layer::environment*, set_object_environment; fill_object_environment
 * no render); faltava o lugar no painel. Par do iOS: `objectLightSection`.
 */
@Composable
internal fun ObjectLightSection(env: PanelEnv) {
    val store = env.store
    androidx.compose.runtime.LaunchedEffect(store.primary) { store.refreshObjectEnvironment() }
    val e = store.objectEnvironment ?: return
    if (e.size < 5) return
    val asset = store.objectEnvironmentAsset
    val own = e[0] >= 0.5f
    // Estúdio pronto: a chave "STUD" + o número do estúdio (1..4) no lugar do asset.
    val studio = if (own && (asset and -0x100000000L) == com.aurea.aurea.state.OBJECT_STUDIO_KEY) (asset and 0xFFFFFFFFL).toInt() else 0
    val hdr = own && studio == 0 && asset != 0L
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) store.importObjectHdri(uri)
    }
    val launchHdr = { pick.launch(arrayOf("image/vnd.radiance", "image/x-exr", "application/zip", "application/octet-stream", "*/*")) }
    EnvSection(stringResource(R.string.m3d_obj_light), stringResource(R.string.m3d_obj_light_hint), Modifier.testTag("env3d.objectLight")) {
        EnvChoices {
            EnvChoice(stringResource(R.string.m3d_obj_light_scene), !own, "panel3d.objlight.scene") { if (own) store.setObjectEnvironment(0) }
            for (i in 1 until EnvStudios.size) {
                EnvChoice(stringResource(EnvStudios[i]), studio == i, "panel3d.objlight.$i") { if (studio != i) store.setObjectStudio(i) }
            }
            // Acesa, toca de novo para trocar a imagem.
            EnvChoice(stringResource(R.string.scene031_light_hdr), hdr, "panel3d.objlight.hdr") { launchHdr() }
        }
        if (own) {
            // 1.1.6: cada régua com ◆ (TrackProperty::ObjectLight) — luz e reflexo, giro, exposição e
            // a altura da luz. O giro e a altura giram o mapa inteiro: a luz principal e os reflexos
            // andam juntos. A regra (keyframe ou valor parado) mora no motor.
            val light = remember(store.primary, store.detail, store.curveRevision, store.playhead, e) { store.queryObjectLight() }
            fun look(i: Int) = when {
                (light?.getOrNull(4 + i) ?: 0f) >= 1.5f -> com.aurea.aurea.ui.ds.KeyframeLook.KeyHere
                (light?.getOrNull(4 + i) ?: 0f) >= 0.5f -> com.aurea.aurea.ui.ds.KeyframeLook.Animated
                else -> com.aurea.aurea.ui.ds.KeyframeLook.None
            }
            fun value(i: Int, fallback: Float) = light?.getOrNull(i) ?: fallback
            EnvValueRow(env, stringResource(R.string.m3d_obj_light_intensity), value(0, e[2]) * 100f, 1f, 0f, 2000f, "%", 100f, "luz do objeto",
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
            EnvValueRow(env, stringResource(R.string.scene_exposure), value(2, e[4]) * 100f, 1f, 5f, 400f, "%", 100f, "luz do objeto",
                keyframe = look(2), onKeyframe = { store.toggleObjectLightKey(2) }, keyTag = "panel3d.objlight.exposure.key") {
                store.setObjectLightParam(2, it / 100f)
            }
            EnvHint(stringResource(R.string.m3d_obj_light_keys_hint))
        }
    }
}

/**
 * OBJETO (aba Material): projeta / recebe sombra — eram do ambiente, mas são
 * deste objeto. O "Mostrar interior" continua logo abaixo ([InteriorToggle]).
 */
@Composable
internal fun ObjectShadowSection(store: EditorStore) {
    val sh by remember(store) { derivedStateOf { store.modelShadows } }
    val cur = sh ?: return
    EnvSection(stringResource(R.string.env3d_section_object), null, Modifier.testTag("env3d.object")) {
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
    var open by rememberSaveable(title) { mutableStateOf(startOpen) }
    val turn by animateFloatAsState(if (open) 90f else 0f, tween(300), label = "env.section")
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
private fun EnvButton(label: String, tag: String, on: Boolean = false, onClick: () -> Unit) =
    EnvChoice(label, on, tag, onClick = onClick)

/** Linha "rótulo · interruptor" de 44 dp (a linha toda toca). */
@Composable
private fun EnvToggle(label: String, on: Boolean, tag: String, onChange: (Boolean) -> Unit) {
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
    EnvLine(label) {
        com.aurea.aurea.ui.ds.ColorWell(com.aurea.aurea.ui.ds.rgbaColor(display),
            Modifier.padding(vertical = 4.dp).height(36.dp).width(52.dp).testTag(tag).semantics { contentDescription = label }) {
            store.beginGesture(gesture)
            env.openColor(ColorRequest(display.copyOf(), onChange = { r, g, b, _ ->
                val next = com.aurea.aurea.ui.ds.displayToEngine(r, g, b, 1f)
                for (c in 0..2) change(parameter + c, next[c])
            }, onDone = { store.endGesture() }, withAlpha = false))
        }
    }
}

/** Linha "rótulo · conteúdo à direita". */
@Composable
private fun EnvLine(label: String, trailing: @Composable () -> Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min = 44.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(label, modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp)))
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
