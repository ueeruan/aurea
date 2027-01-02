package com.aurea.aurea.editor.panels

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.ui.ds.LocalAmParams
import com.aurea.aurea.ui.theme.CupertinoGlyph

// =============================================================================
// FERRAMENTAS DE CENA 3D (22/12/2026): Deformar 3D, Repetidor 3D, Espalhar na superfície, Queda
// com física e, na câmera, Movimento de câmera. São efeitos do motor lidos pela cena 3D
// (engine/src/effects/builtin/Scene3DToolEffects.cpp): os parâmetros, o ◆, as predefinições e o
// desfazer são os do painel Efeitos. Aqui só fica a porta de entrada.
// Par do iOS: Scene3DTools.swift, com os mesmos ids.
// =============================================================================

internal const val DEFORM3D_KEY = "aurea.3d.deform"
internal const val REPEAT3D_KEY = "aurea.3d.replicator"
internal const val SCATTER3D_KEY = "aurea.3d.scatter_surface"
internal const val PHYSICS3D_KEY = "aurea.3d.physics"
internal const val FORCE3D_KEY = "aurea.3d.force_field"
internal const val CAMERA_MOTION_KEY = "aurea.camera.motion"

/** Abre os controles do efeito [key] na camada: o que já existe ou, sem ele (ou com [another]), um novo. */
internal fun openSceneTool(env: PanelEnv, key: String, another: Boolean = false) {
    val store = env.store
    val type = effectTypeId(key)
    if (!another && store.effects.any { it.typeId == type }) store.focusExistingEffect(type)
    else store.addEffectAndFocus(type)
    env.onOpenPanel(EditorPanel.Effects)
}

/** O nome do preset destas ferramentas pelo id estável do motor. Par do iOS: `sceneToolPresetKey`. */
@androidx.annotation.StringRes
internal fun sceneToolPresetLabel(id: String): Int? = when (id) {
    "deform_twist" -> R.string.fxp_deform_twist
    "deform_arc" -> R.string.fxp_deform_arc
    "deform_ring" -> R.string.fxp_deform_ring
    "deform_tip" -> R.string.fxp_deform_tip
    "deform_flag" -> R.string.fxp_deform_flag
    "deform_jelly" -> R.string.fxp_deform_jelly
    "deform_ball" -> R.string.fxp_deform_ball
    "physics_fall" -> R.string.fxp_physics_fall
    "physics_rubber" -> R.string.fxp_physics_rubber
    "physics_burst" -> R.string.fxp_physics_burst
    "physics_build" -> R.string.fxp_physics_build
    "force_magnet" -> R.string.fxp_force_magnet
    "force_orbit" -> R.string.fxp_force_orbit
    "force_repel" -> R.string.fxp_force_repel
    "force_galaxy" -> R.string.fxp_force_galaxy
    "camera_hand" -> R.string.fxp_camera_hand
    "camera_action" -> R.string.fxp_camera_action
    "camera_orbit" -> R.string.fxp_camera_orbit
    "copies_sphere" -> R.string.copies_sphere
    "copies_spiral" -> R.string.copies_spiral
    "copies_cube" -> R.string.copies_cube
    "copies_rise" -> R.string.copies_rise
    else -> null
}

/** O cartão do objeto 3D (forma, texto e modelo). */
@Composable
internal fun Scene3DToolsCard(env: PanelEnv) {
    val store = env.store
    val deforms = store.effects.count { it.typeId == effectTypeId(DEFORM3D_KEY) }
    val tools = listOf(
        Triple(DEFORM3D_KEY, R.string.fx3d_name_deform, R.string.fx3d_desc_deform),
        Triple(REPEAT3D_KEY, R.string.fx_model_repeat, R.string.fx_model_repeat_desc),
        Triple(SCATTER3D_KEY, R.string.fx3d_name_scatter, R.string.fx3d_desc_scatter),
        Triple(PHYSICS3D_KEY, R.string.fx3d_name_physics, R.string.fx3d_desc_physics),
        Triple(FORCE3D_KEY, R.string.fx3d_name_force, R.string.fx3d_desc_force),
    )
    if (LocalAmParams.current) {
        AmCard(stringResource(R.string.s3t_title), tag = "panel3d.tools") {
            tools.forEach { (key, name, _) ->
                val used = store.effects.count { it.typeId == effectTypeId(key) }
                AmNavRow(null, stringResource(name), "panel3d.fx.${key.removePrefix("aurea.3d.")}",
                    value = if (used > 0) "$used" else null) { openSceneTool(env, key) }
                if (key == DEFORM3D_KEY && deforms > 0)
                    AmNavRow(CupertinoGlyph.Plus, stringResource(R.string.s3t_deform_more), "panel3d.fx.deform.more", chevron = false) {
                        openSceneTool(env, key, another = true)
                    }
            }
        }
        return
    }
    Column(Modifier.fillMaxWidth()) {
        tools.forEach { (key, name, hint) ->
            Spacer(Modifier.height(6.dp))
            Box(Modifier.testTag("panel3d.fx.${key.removePrefix("aurea.3d.")}")) {
                ActionCard(stringResource(name), stringResource(hint)) { openSceneTool(env, key) }
            }
        }
        if (deforms > 0) {
            Spacer(Modifier.height(6.dp))
            Box(Modifier.testTag("panel3d.fx.deform.more")) {
                ActionCard(stringResource(R.string.s3t_deform_more), null) { openSceneTool(env, DEFORM3D_KEY, another = true) }
            }
        }
    }
}

/** A linha da câmera (aba Visão): tremor, órbita, zoom de vertigem e foco automático. */
@Composable
internal fun CameraMotionRow(env: PanelEnv) {
    val on = env.store.effects.any { it.typeId == effectTypeId(CAMERA_MOTION_KEY) }
    PanelItemRow(CupertinoGlyph.Videocam, stringResource(R.string.fx3d_name_camera_motion), "camera.motion",
        on = on, chevron = true) { openSceneTool(env, CAMERA_MOTION_KEY) }
}
