package com.aurea.aurea.editor.panels

import com.aurea.aurea.ui.ds.LocalAureaMin
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.Image3DField
import com.aurea.aurea.state.Shape3DCatalog
import com.aurea.aurea.state.Shape3DInfo
import com.aurea.aurea.state.Text3DInfo
import com.aurea.aurea.state.Text3DPreset
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.ds.swatchColor
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// 18/12/2026: as partes e as faces escolhem-se no SELETOR DE MATERIAL (MaterialPicker.kt) e as
// réguas usam a linha enxuta (rótulo e valor numa linha, régua embaixo).
//
// COR 3D (refeita em 16/12/2026 a pedido do dono: "tudo mal feito, ninguém
// consegue usar"). As MESMAS quatro abas em todo objeto 3D — modelo, forma,
// texto e imagem 3D —, uma pergunta em cada uma, sem sanfona:
//
//   Visual — as bolas dos materiais; um toque troca a aparência inteira.
//   Cor    — a cor e as réguas (metal, rugosidade, brilho). Objeto com partes:
//            as fichas em cima escolhem "Tudo" ou uma parte.
//   Imagem — a foto, o vídeo ou a camada que cobre o objeto.
//   Luz    — a luz só deste objeto, a sombra e o atalho para o Ambiente 3D.
//
// As regras moram no motor; cada controle chama o comando que já existia. Par do
// iOS: Scene3DPanels.swift (`Color3DView`).
// =============================================================================

@Composable
private fun Page(tag: String, content: @Composable ColumnScope.() -> Unit) =
    Column(Modifier.fillMaxWidth().padding(horizontal = kitSide(12.dp)).testTag(tag), content = content)

// --- Visual -----------------------------------------------------------------------

@Composable
internal fun Look3DTab(env: PanelEnv, text: Text3DInfo?, image: FloatArray?, shape: Shape3DInfo? = null) {
    val store = env.store
    val layer = store.primary ?: return
    val am = com.aurea.aurea.ui.ds.LocalAmParams.current
    if (LocalAureaMin.current) { LookMinPage(env, text, image, shape); return }
    Page("panel3d.lookTab") {
        if (text != null || image != null) {
            // O Cartoon e o Pôster são só do texto 3D (o motor recusa na Imagem 3D).
            val presets = Text3DPreset.shown(text != null)
            val kind = if (text != null) "text3d" else "image3d"
            KitGroup(stringResource(R.string.ui3d_ready_materials), "panel3d.readyMaterials") { LookGrid {
                presets.forEach { preset ->
                    Box {
                        LookBall(stringResource(preset.labelRes), rememberPresetThumb(store, preset.ordinal), Text3DPresetSwatch[preset] ?: Color.White,
                            on = text?.readyPreset == preset, Modifier.testTag("$kind.materialPreset.${preset.ordinal}")) {
                            if (text != null) store.applyText3DPreset(preset) else store.applyImage3DPreset(preset)
                        }
                        if (preset == Text3DPreset.InkPoster && com.aurea.aurea.effects.Text3DGate.locked()) com.aurea.aurea.effects.HyperLockBadge(Modifier.align(Alignment.TopEnd))
                    }
                }
            } }
            if (text != null && !text.flat) {
                val look = remember(layer, store.curveRevision, store.modelClipRevision, store.detail, store.panelPlayhead) { store.modelMaterialPreset(layer) }
                KitGroup(stringResource(R.string.m3d_metal_finishes), "panel3d.metals") { MetalLookGrid(env, look, withOriginal = true) }
                if (am) AmCard(stringResource(R.string.mat_library), tag = "panel3d.libraryCard") { LibraryLookGrid(env, look, -1) }
            }
        } else {
            // FBX/OBJ com textura/.mtl que não veio junto: o mesmo "Importar texturas" do import.
            MissingTexturesRow(store, layer)
            // Com mais de um material, o visual vale para o objeto inteiro ou só para a parte escolhida.
            val materials = remember(layer, store.curveRevision, store.modelClipRevision, store.detail, store.panelPlayhead) { if (am) store.queryMaterials() else emptyList() }
            val target = (if (!am) -1 else if (shape != null) store.shapePartOf(layer) else ModelPartPick.of(layer))
                .takeIf { t -> t < 0 || materials.any { it[0].toInt() == t } } ?: -1
            val look = remember(layer, target, store.curveRevision, store.modelClipRevision, store.detail, store.panelPlayhead) { store.modelMaterialPreset(layer, target) }
            if (materials.size > 1) AmCard(stringResource(R.string.m3d_apply_to), tag = "panel3d.applyTo") {
                MaterialTargetPicker(env, stringResource(R.string.ui3d_tab_material), "panel3d.lookTarget", shape, materials, target)
            }
            KitGroup(stringResource(R.string.ui3d_ready_materials), "panel3d.readyMaterials") { ModelLookGrid(env, look, target) }
            KitGroup(stringResource(R.string.m3d_metal_finishes), "panel3d.metals") { MetalLookGrid(env, look, withOriginal = false, target = target) }
            if (am && shape?.kind != Shape3DCatalog.CLOUD) AmCard(stringResource(R.string.mat_library), tag = "panel3d.libraryCard") { LibraryLookGrid(env, look, target) }
        }
    }
}

@Composable
private fun MissingTexturesRow(store: EditorStore, layer: Long) {
    val missing = remember(layer, store.detail, store.curveRevision) { store.selectedModelMissingTextures() }
    if (missing > 0 && com.aurea.aurea.ui.ds.LocalAmParams.current) AmNavRow(CupertinoGlyph.Photo, stringResource(R.string.model_textures_missing, missing), "panel3d.missingTextures") { store.askModelTextures() }
    else if (missing > 0) Row(Modifier.fillMaxWidth().heightIn(min = 48.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(R.string.model_textures_missing, missing), modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.sp)))
        KitChip(stringResource(R.string.model_textures_title), on = false) { store.askModelTextures() }
    }
}

// --- Cor --------------------------------------------------------------------------

@Composable
internal fun Color3DTab(env: PanelEnv, text: Text3DInfo?, image: FloatArray?, shape: Shape3DInfo?) {
    Page("panel3d.colorTab") {
        Spacer(Modifier.height(kitSide(6.dp)))
        when {
            text != null && text.cartoon -> CartoonColors(env, text)
            text != null && text.glow -> GlowColors(env, text)
            text != null -> TextColors(env, text)
            image != null -> ImageColors(env, image)
            shape?.kind == Shape3DCatalog.CLOUD -> CloudColors(env, shape)
            else -> PartColors(env, shape)
        }
    }
}

/** Modelo e forma 3D: "Tudo" ou uma parte, a cor e as réguas (o ◆ fica na coluna da esquerda). */
@Composable
private fun PartColors(env: PanelEnv, shape: Shape3DInfo?) {
    val store = env.store
    val layer = store.primary ?: return
    val detail = store.detail
    val revision = store.curveRevision
    val clipRevision = store.modelClipRevision
    val playhead = store.panelPlayhead
    val materials = remember(layer, detail, revision, clipRevision, playhead) { store.queryMaterials() }
    if (materials.isEmpty()) {
        KitHint(stringResource(R.string.m3d_no_materials))
        return
    }
    val locked = detail?.locked == true
    // Na forma 3D a parte é a mesma do palco (o gizmo vai junto).
    val target = (if (shape != null) store.shapePartOf(layer) else ModelPartPick.of(layer)).takeIf { t -> t < 0 || materials.any { it[0].toInt() == t } } ?: -1
    val values = materials.firstOrNull { it[0].toInt() == target } ?: materials.first()
    val targets = if (target < 0) materials.map { it[0].toInt() }.toSet() else setOf(target)
    val local = detail?.localFrame(playhead)
    val keys = store.primaryKeys().filter { it.property == TrackProperty.MATERIAL_PARAM && it.effectIndex in targets }
    fun lookOf(mask: Int): KeyframeLook {
        val ks = keys.filter { (mask shr it.paramIndex) and 1 == 1 }
        return when { ks.any { it.time == local } -> KeyframeLook.KeyHere; ks.isNotEmpty() -> KeyframeLook.Animated; else -> KeyframeLook.None }
    }
    AmGroup(stringResource(R.string.ui3d_tab_material), "panel3d.material") {
    // 18/12/2026: o seletor de material (rascunho do dono) no lugar da fileira de fichas cortada.
    MaterialTargetPicker(env, stringResource(R.string.ui3d_tab_material), "panel3d.materialPicker", shape, materials, target)
    ModelColorRow(env, stringResource(R.string.panel_cor), floatArrayOf(values[2], values[3], values[4]), 0, MASK_COLOR,
        target, lookOf(MASK_COLOR), locked, "panel3d.mat.color", "cor do modelo 3D")
    // Sem caixas: metálico e rugosidade ficam na aba Material, embaixo das bolas.
    if (!LocalAureaMin.current) {
    MaterialSlider(env, stringResource(R.string.pn_t3d_metallic), values[2 + PARAM_METAL], PARAM_METAL, target, lookOf(1 shl PARAM_METAL), "panel3d.mat.metal")
    MaterialSlider(env, stringResource(R.string.pn_t3d_roughness), values[2 + PARAM_ROUGH], PARAM_ROUGH, target, lookOf(1 shl PARAM_ROUGH), "panel3d.mat.rough")
    }
    MaterialSlider(env, stringResource(R.string.panel_opacidade), values[2 + PARAM_OPACITY], PARAM_OPACITY, target, lookOf(1 shl PARAM_OPACITY), "panel3d.mat.opacity")
    }
    // BRILHO (v76): a luz própria do material — cor e intensidade, cada uma com ◆.
    val glow = remember(layer, revision, clipRevision, playhead, target, detail) { store.modelMaterialEmission(layer, target) }
    if (glow != null && glow.size >= 4) AmGroup(stringResource(R.string.m3d_glow), "panel3d.glow") {
        MaterialSlider(env, stringResource(R.string.m3d_glow), glow[3], PARAM_GLOW_STRENGTH, target,
            lookOf(1 shl PARAM_GLOW_STRENGTH), "panel3d.mat.glow.strength", maxPct = 2000f)
        ModelColorRow(env, stringResource(R.string.m3d_glow_color), floatArrayOf(glow[0], glow[1], glow[2]), PARAM_GLOW, MASK_GLOW_COLOR,
            target, lookOf(MASK_GLOW_COLOR), locked, "panel3d.mat.glow.color", "brilho do modelo 3D")
    }
    // MATERIAL AVANÇADO: vidro, verniz, tecido, pele, brilho e marcas (só no fluxo em cartões).
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) {
        val lobes = remember(layer, revision, clipRevision, playhead, target, detail) { store.modelMaterialLobes(layer, target) }
        if (lobes != null) MaterialLobeCards(env, lobes, target)
    }
}

@Composable
internal fun shapePartLabel(shape: Shape3DInfo, part: Int): String {
    val name = Shape3DCatalog.partName(shape.kind, part)
    return if (Shape3DCatalog.numbered(shape.kind, part)) stringResource(name, part + 1) else stringResource(name)
}

@Composable
private fun CloudColors(env: PanelEnv, shape: Shape3DInfo) {
    val store = env.store
    val shown = shape.colors.firstOrNull() ?: return
    AmGroup(stringResource(R.string.ui3d_tab_material), "panel3d.material") {
    ColorLine(stringResource(R.string.panel_cor), swatchColor(shown[0], shown[1], shown[2])) {
        store.beginGesture("cor da parte")
        env.openColor(ColorRequest(shown.copyOf(), onChange = { r, g, b, _ -> store.setShapePartColor(0, floatArrayOf(r, g, b, 1f)) },
            onDone = { store.endGesture() }))
    }
    CloudMaterialControls(env)
    }
}

/** Texto 3D: cor, metal, rugosidade e brilho (◆ na linha); a lateral e o chanfro em cor própria só se a pessoa quiser. */
@Composable
private fun TextColors(env: PanelEnv, info: Text3DInfo) {
    val store = env.store
    // Com keyframe, a linha mostra o valor no cabeçote e a régua grava no keyframe (motor).
    val keys = remember(store.primary, store.detail, store.curveRevision, store.panelPlayhead, info) { store.queryText3DMaterialKeys() }
    val none = KeyframeLook.None
    fun look(row: Int) = when {
        (keys?.getOrNull(row) ?: 0f) >= 1.5f -> KeyframeLook.KeyHere
        (keys?.getOrNull(row) ?: 0f) >= 0.5f -> KeyframeLook.Animated
        else -> none
    }
    fun keyed(row: Int, at: Int, still: Float) = if (keys != null && look(row) != none) keys[at] else still
    val color = if (keys != null && look(0) != none) floatArrayOf(keys[6], keys[7], keys[8], 1f) else info.color
    AmGroup(stringResource(R.string.ui3d_tab_material), "text3d.material") {
    KeyedColorLine(stringResource(R.string.panel_cor), swatchColor(color[0], color[1], color[2]), look(0), "text3d.material.color.key",
        onKeyframe = { store.toggleText3DMaterialKey(0) }) {
        store.beginGesture("cor do texto 3D")
        env.openColor(ColorRequest(color.copyOf(), onChange = { r, g, b, _ ->
            store.text3d?.let { store.setText3D(it.copy(color = floatArrayOf(r, g, b, 1f)), lazy = true) }
        }, onDone = { store.endGesture() }))
    }
    T3DRow(env, stringResource(R.string.pn_t3d_metallic), keyed(1, 9, info.metallic), 1f, 0f, "metalico",
        keyframe = look(1), onKeyframe = { store.toggleText3DMaterialKey(1) }, keyTag = "text3d.material.metallic.key") { t, v -> t.copy(metallic = v) }
    T3DRow(env, stringResource(R.string.pn_t3d_roughness), keyed(2, 10, info.roughness), 1f, 0.35f, "rugosidade",
        keyframe = look(2), onKeyframe = { store.toggleText3DMaterialKey(2) }, keyTag = "text3d.material.roughness.key") { t, v -> t.copy(roughness = v) }
    T3DRow(env, stringResource(R.string.pn_t3d_specular), info.specular, 1f, 1f, "especular") { t, v -> t.copy(specular = v) }
    KitChoice(stringResource(R.string.ui3d_finish), FinishLabels.map { stringResource(it) }, info.surfaceFinish, "text3d.finish") { index ->
        store.text3d?.let { store.setText3D(it.copy(surfaceFinish = index)) }
    }
    }
    KitGroup(stringResource(R.string.m3d_glow), "text3d.glow") {
    ColorLine(stringResource(R.string.m3d_glow_color), swatchColor(info.emissive[0], info.emissive[1], info.emissive[2])) {
        store.beginGesture("emissao do texto 3D")
        env.openColor(ColorRequest(info.emissive.copyOf(), onChange = { r, g, b, _ ->
            store.text3d?.let { store.setText3D(it.copy(emissive = floatArrayOf(r, g, b)), lazy = true) }
        }, onDone = { store.endGesture() }))
    }
    T3DRow(env, stringResource(R.string.panel_intensidade), info.emissiveStrength, 8f, 1f, "forca da emissao", step = 2f) { t, v -> t.copy(emissiveStrength = v) }
    }
    val setRegions: (Boolean) -> Unit = { on -> store.text3d?.let { store.setText3D(it.copy(regionMaterials = on)) } }
    val regions: @Composable ColumnScope.() -> Unit = {
        // Frente = a cor acima. Aqui vão o chanfro e a lateral.
        val bevel = if (keys != null && look(4) != none) floatArrayOf(keys[12], keys[13], keys[14], 1f) else info.bevelColor
        val bevelName = stringResource(R.string.pn_t3d_region_bevel)
        KeyedColorLine(bevelName, swatchColor(bevel[0], bevel[1], bevel[2]), look(4), "text3d.material.bevelColor.key",
            onKeyframe = { store.toggleText3DMaterialKey(4) }) {
            store.beginGesture("cor do chanfro")
            env.openColor(ColorRequest(bevel.copyOf(), onChange = { r, g, b, _ ->
                store.text3d?.let { store.setText3D(it.copy(bevelColor = floatArrayOf(r, g, b, 1f)), lazy = true) }
            }, onDone = { store.endGesture() }))
        }
        T3DRow(env, stringResource(R.string.pn_t3d_metallic) + " · " + bevelName, keyed(5, 15, info.bevelMetallic), 1f, 0f, "metalico do chanfro",
            keyframe = look(5), onKeyframe = { store.toggleText3DMaterialKey(5) }, keyTag = "text3d.material.bevelMetallic.key") { t, v -> t.copy(bevelMetallic = v) }
        T3DRow(env, stringResource(R.string.pn_t3d_roughness) + " · " + stringResource(R.string.pn_t3d_region_side), keyed(3, 11, info.sideRoughness), 1f, 0.35f,
            "rugosidade da lateral", keyframe = look(3), onKeyframe = { store.toggleText3DMaterialKey(3) },
            keyTag = "text3d.material.sideRoughness.key") { t, v -> t.copy(sideRoughness = v) }
    }
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) AmCard(stringResource(R.string.c3d_sides), Modifier.testTag("text3d.regions"), "text3d.regions", on = info.regionMaterials, onSwitch = setRegions, content = regions)
    else {
        Box(Modifier.testTag("text3d.regions")) { ToggleLine(stringResource(R.string.c3d_sides), info.regionMaterials, onChange = setRegions) }
        if (info.regionMaterials) Column(Modifier.fillMaxWidth(), content = regions)
    }
    WholeObjectLobes(env)
}

/** Imagem 3D: uma face por vez (a frente é a própria foto, então só tem as réguas). */
@Composable
private fun ImageColors(env: PanelEnv, f: FloatArray) {
    val store = env.store
    var face by rememberSaveable(store.primary) { mutableIntStateOf(0) }
    // As faces no mesmo seletor do material (a frente é a própria foto: bola branca).
    val faceAt = intArrayOf(-1, Image3DField.SIDE, Image3DField.BEVEL_REGION, Image3DField.BACK)
    val faces = listOf(R.string.image3d_front, R.string.pn_t3d_region_side, R.string.pn_t3d_region_bevel, R.string.image3d_back).mapIndexed { i, label ->
        val at = faceAt[i]
        MaterialOption(i, stringResource(label), null, if (at < 0) Color.White else swatchColor(f[at], f[at + 1], f[at + 2]), "image3d.face.$i")
    }
    AmGroup(stringResource(R.string.ui3d_tab_material), "image3d.material") {
    MaterialPicker(stringResource(R.string.mat3d_face), faces, face, "image3d.facePicker") { face = it }
    if (face == 0) {
        I3DRow(env, stringResource(R.string.pn_t3d_metallic), f, Image3DField.FRONT_METALLIC, 1f, 0f, "metalico da frente")
        I3DRow(env, stringResource(R.string.pn_t3d_roughness), f, Image3DField.FRONT_ROUGHNESS, 1f, 0.45f, "rugosidade da frente")
        return@AmGroup
    }
    val at = intArrayOf(0, Image3DField.SIDE, Image3DField.BEVEL_REGION, Image3DField.BACK)[face]
    ColorLine(stringResource(R.string.panel_cor), swatchColor(f[at], f[at + 1], f[at + 2])) {
        store.beginGesture("cor da imagem 3D")
        env.openColor(ColorRequest(floatArrayOf(f[at], f[at + 1], f[at + 2], 1f), onChange = { r, g, b, _ ->
            store.setImage3D(lazy = true) { it[at] = r; it[at + 1] = g; it[at + 2] = b }
        }, onDone = { store.endGesture() }))
    }
    I3DRow(env, stringResource(R.string.pn_t3d_metallic), f, at + 3, 1f, 0f, "metalico da imagem 3D")
    I3DRow(env, stringResource(R.string.pn_t3d_roughness), f, at + 4, 1f, 0.35f, "rugosidade da imagem 3D")
    }
    WholeObjectLobes(env)
}

/**
 * 0.5.4 CARTOON: frente, lateral (automática = tom mais escuro da frente),
 * brilho e o contorno (cor e largura em px da composição, com ◆ — trilha
 * TrackProperty::Text3DOutline). A regra mora no motor (Text3D.cpp).
 */
@Composable
private fun CartoonColors(env: PanelEnv, info: Text3DInfo) {
    val store = env.store
    val playhead = store.panelPlayhead
    val outline = remember(store.primary, store.detail, store.curveRevision, playhead, info) { store.queryText3DOutline() }
    fun look(v: Float) = when {
        v >= 1.5f -> KeyframeLook.KeyHere
        v >= 0.5f -> KeyframeLook.Animated
        else -> KeyframeLook.None
    }
    val widthLook = look(outline?.getOrNull(4) ?: 0f)
    val colorLook = look(outline?.getOrNull(5) ?: 0f)
    val width = outline?.getOrNull(0) ?: info.outlineWidth
    val ink = if (outline != null) floatArrayOf(outline[1], outline[2], outline[3], 1f) else info.outlineColor
    AmGroup(stringResource(R.string.ui3d_tab_material), "text3d.material") {
    ColorLine(stringResource(R.string.panel_cor), swatchColor(info.color[0], info.color[1], info.color[2])) {
        store.beginGesture("cor do texto 3D")
        env.openColor(ColorRequest(info.color.copyOf(), onChange = { r, g, b, _ ->
            store.text3d?.let { store.setText3D(it.copy(color = floatArrayOf(r, g, b, 1f)), lazy = true) }
        }, onDone = { store.endGesture() }))
    }
    Box(Modifier.testTag("text3d.cartoon.sideAuto")) {
        ToggleLine(stringResource(R.string.t3d_cartoon_side_auto), info.toonSideAuto) { on ->
            store.text3d?.let { store.setText3D(it.copy(toonSideAuto = on)) }
        }
    }
    if (!info.toonSideAuto) {
        ColorLine(stringResource(R.string.t3d_cartoon_side), swatchColor(info.toonSideColor[0], info.toonSideColor[1], info.toonSideColor[2])) {
            store.beginGesture("lateral do cartoon")
            env.openColor(ColorRequest(info.toonSideColor.copyOf(), onChange = { r, g, b, _ ->
                store.text3d?.let { store.setText3D(it.copy(toonSideColor = floatArrayOf(r, g, b, 1f)), lazy = true) }
            }, onDone = { store.endGesture() }))
        }
    }
    Box(Modifier.testTag("text3d.cartoon.highlight")) {
        T3DRow(env, stringResource(R.string.t3d_cartoon_highlight), info.toonHighlight, 1f, 0.45f, "brilho do cartoon") { t, v ->
            t.copy(toonHighlight = v)
        }
    }
    }
    AmGroup(stringResource(R.string.t3d_cartoon_outline_width), "text3d.cartoon.outline") {
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) AmColorRow(stringResource(R.string.t3d_cartoon_outline_color), swatchColor(ink[0], ink[1], ink[2]), Modifier.testTag("text3d.cartoon.outlineColor"),
        "text3d.cartoon.outlineColor", colorLook, { store.toggleText3DOutlineKey(1) }) {
        store.beginGesture("cor do contorno")
        env.openColor(ColorRequest(ink.copyOf(), onChange = { r, g, b, _ ->
            store.setText3DOutlineColor(r, g, b, keyed = colorLook != KeyframeLook.None)
        }, onDone = { store.endGesture() }))
    } else Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.weight(1f).testTag("text3d.cartoon.outlineColor")) {
            ColorLine(stringResource(R.string.t3d_cartoon_outline_color), swatchColor(ink[0], ink[1], ink[2])) {
                store.beginGesture("cor do contorno")
                env.openColor(ColorRequest(ink.copyOf(), onChange = { r, g, b, _ ->
                    store.setText3DOutlineColor(r, g, b, keyed = colorLook != KeyframeLook.None)
                }, onDone = { store.endGesture() }))
            }
        }
        val colorLabel = stringResource(R.string.t3d_cartoon_outline_color)
        val action = stringResource(if (colorLook == KeyframeLook.KeyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui)
        Box(
            Modifier.size(44.dp, 52.dp).testTag("text3d.cartoon.outlineColor.key")
                .semantics { contentDescription = "$action · $colorLabel" }
                .tocavel(onClick = { store.toggleText3DOutlineKey(1) }),
            contentAlignment = Alignment.Center,
        ) { com.aurea.aurea.ui.ds.KeyframeDiamondIcon(colorLook, enabled = true) }
    }
    val widthGesture = "largura do contorno"
    Box(Modifier.testTag("text3d.cartoon.outlineWidth")) {
        HumanRow(
            env, stringResource(R.string.t3d_cartoon_outline_width), width, 0.5f, 0f, 64f, "px", 1, 8f,
            onStart = { store.beginGesture(widthGesture) },
            onValue = { store.setText3DOutlineWidth(it, keyed = widthLook != KeyframeLook.None, lazy = true) },
            onEnd = { store.endGesture() },
            onCommit = { v ->
                store.beginGesture(widthGesture)
                store.setText3DOutlineWidth(v, keyed = widthLook != KeyframeLook.None)
                store.endGesture()
            },
            keyframe = widthLook,
            onKeyframe = { store.toggleText3DOutlineKey(0) },
            keyTag = "text3d.cartoon.outlineWidth.key",
        )
    }
    }
    KitNote(stringResource(R.string.t3d_cartoon_hint))
}

/**
 * 2.0.0 HALO: a frente, o halo (cor no meio e nas pontas, tamanho e força), a lateral
 * (automática = quase preta) e o bloco comprido na diagonal. A regra mora no motor (Text3D.cpp).
 */
@Composable
private fun GlowColors(env: PanelEnv, info: Text3DInfo) {
    val store = env.store
    @Composable
    fun line(label: Int, tag: String, rgb: FloatArray, gesture: String, apply: (Text3DInfo, FloatArray) -> Text3DInfo) {
        Box(Modifier.testTag(tag)) {
            ColorLine(stringResource(label), swatchColor(rgb[0], rgb[1], rgb[2])) {
                store.beginGesture(gesture)
                env.openColor(ColorRequest(rgb.copyOf(), onChange = { r, g, b, _ ->
                    store.text3d?.let { store.setText3D(apply(it, floatArrayOf(r, g, b, 1f)), lazy = true) }
                }, onDone = { store.endGesture() }))
            }
        }
    }
    AmGroup(stringResource(R.string.ui3d_tab_material), "text3d.material") {
        line(R.string.panel_cor, "text3d.glow.front", info.color, "cor do texto 3D") { t, c -> t.copy(color = c) }
        line(R.string.t3d_glow_color, "text3d.glow.color", info.glowColor, "cor do halo") { t, c -> t.copy(glowColor = c) }
        line(R.string.t3d_glow_edge, "text3d.glow.edge", info.glowEdgeColor, "cor do halo nas pontas") { t, c -> t.copy(glowEdgeColor = c) }
        Box(Modifier.testTag("text3d.glow.size")) {
            T3DRow(env, stringResource(R.string.t3d_glow_size), info.glowSize, 2f, .75f, "tamanho do halo") { t, v -> t.copy(glowSize = v) }
        }
        Box(Modifier.testTag("text3d.glow.strength")) {
            T3DRow(env, stringResource(R.string.t3d_glow_strength), info.glowStrength, 1f, .75f, "força do halo") { t, v -> t.copy(glowStrength = v) }
        }
        Box(Modifier.testTag("text3d.glow.length")) {
            T3DRow(env, stringResource(R.string.t3d_drop_length), info.dropLength, 20f, 0f, "comprimento do bloco", step = 2f) { t, v -> t.copy(dropLength = v) }
        }
        if (info.dropLength > 0f) Box(Modifier.testTag("text3d.glow.angle")) {
            T3DRow(env, stringResource(R.string.t3d_drop_angle), info.dropAngle, 180f, 45f, "direção do bloco", step = 1f,
                min = -180f, factor = 1f, unit = "°") { t, v -> t.copy(dropAngle = v) }
        }
        Box(Modifier.testTag("text3d.glow.sideAuto")) {
            ToggleLine(stringResource(R.string.t3d_glow_side), info.toonSideAuto) { on -> store.text3d?.let { store.setText3D(it.copy(toonSideAuto = on)) } }
        }
        if (!info.toonSideAuto) line(R.string.t3d_cartoon_side, "text3d.glow.side", info.toonSideColor, "lateral do texto 3D") { t, c -> t.copy(toonSideColor = c) }
    }
}

/** Interior e "sem luz" (só a cor pura), quando o objeto tem. */
@Composable
internal fun LightExtraToggles(store: EditorStore) {
    InteriorToggle(store)
    val layer = store.primary
    if (layer != null && store.text3d == null && store.image3d == null) {
        val unlit = remember(layer, store.curveRevision, store.modelClipRevision, store.detail) { store.modelUnlitColors(layer) }
        Box(Modifier.testTag("panel3d.material.unlit")) {
            ToggleLine(stringResource(R.string.c3d_unlit), unlit) { if (store.detail?.locked != true) store.setModelUnlitColors(layer, it) }
        }
    }
}

/**
 * MATERIAL sem caixas (31/12/2026): uma fileira só de bolas (prontos, metais e realistas) e, embaixo,
 * Metálico e Rugosidade. Com mais de um material, a primeira linha diz qual parte recebe.
 */
@Composable
private fun LookMinPage(env: PanelEnv, text: Text3DInfo?, image: FloatArray?, shape: Shape3DInfo?) {
    val store = env.store
    val layer = store.primary ?: return
    val playhead = store.panelPlayhead
    Column(Modifier.fillMaxWidth().testTag("panel3d.lookTab")) {
        if (text != null || image != null) {
            val presets = Text3DPreset.shown(text != null)
            val kind = if (text != null) "text3d" else "image3d"
            val metals = text != null && !text.flat
            val look = if (metals) remember(layer, store.curveRevision, store.modelClipRevision, store.detail, playhead) { store.modelMaterialPreset(layer) } else -1
            com.aurea.aurea.ui.ds.MinStrip(Modifier.testTag("panel3d.readyMaterials")) {
                androidx.compose.runtime.CompositionLocalProvider(com.aurea.aurea.ui.ds.LocalInMinStrip provides true) {
                    presets.forEach { preset ->
                        Box {
                            LookBall(stringResource(preset.labelRes), rememberPresetThumb(store, preset.ordinal), Text3DPresetSwatch[preset] ?: Color.White,
                                on = text?.readyPreset == preset, Modifier.testTag("$kind.materialPreset.${preset.ordinal}")) {
                                if (text != null) store.applyText3DPreset(preset) else store.applyImage3DPreset(preset)
                            }
                            if (preset == Text3DPreset.InkPoster && com.aurea.aurea.effects.Text3DGate.locked()) com.aurea.aurea.effects.HyperLockBadge(Modifier.align(Alignment.TopEnd))
                        }
                    }
                    if (metals) { MetalLookGrid(env, look, withOriginal = true); LibraryLookGrid(env, look, -1) }
                }
            }
            if (metals) {
                val keys = remember(layer, store.detail, store.curveRevision, playhead, text) { store.queryText3DMaterialKeys() }
                fun lookOf(row: Int) = (keys?.getOrNull(row) ?: 0f).let { if (it >= 1.5f) KeyframeLook.KeyHere else if (it >= 0.5f) KeyframeLook.Animated else KeyframeLook.None }
                fun keyed(row: Int, at: Int, still: Float) = if (keys != null && lookOf(row) != KeyframeLook.None) keys[at] else still
                T3DRow(env, stringResource(R.string.pn_t3d_metallic), keyed(1, 9, text!!.metallic), 1f, 0f, "metalico",
                    keyframe = lookOf(1), onKeyframe = { store.toggleText3DMaterialKey(1) }, keyTag = "text3d.material.metallic.key") { t, v -> t.copy(metallic = v) }
                T3DRow(env, stringResource(R.string.pn_t3d_roughness), keyed(2, 10, text.roughness), 1f, 0.35f, "rugosidade",
                    keyframe = lookOf(2), onKeyframe = { store.toggleText3DMaterialKey(2) }, keyTag = "text3d.material.roughness.key") { t, v -> t.copy(roughness = v) }
            } else if (image != null) {
                I3DRow(env, stringResource(R.string.pn_t3d_metallic), image, Image3DField.FRONT_METALLIC, 1f, 0f, "metalico da frente")
                I3DRow(env, stringResource(R.string.pn_t3d_roughness), image, Image3DField.FRONT_ROUGHNESS, 1f, 0.45f, "rugosidade da frente")
            }
        } else {
            MissingTexturesRow(store, layer)
            val materials = remember(layer, store.curveRevision, store.modelClipRevision, store.detail, playhead) { store.queryMaterials() }
            val target = (if (shape != null) store.shapePartOf(layer) else ModelPartPick.of(layer)).takeIf { t -> t < 0 || materials.any { it[0].toInt() == t } } ?: -1
            val look = remember(layer, target, store.curveRevision, store.modelClipRevision, store.detail, playhead) { store.modelMaterialPreset(layer, target) }
            com.aurea.aurea.ui.ds.MinStrip(Modifier.testTag("panel3d.readyMaterials")) {
                androidx.compose.runtime.CompositionLocalProvider(com.aurea.aurea.ui.ds.LocalInMinStrip provides true) {
                    ModelLookGrid(env, look, target)
                    MetalLookGrid(env, look, withOriginal = false, target = target)
                    if (shape?.kind != Shape3DCatalog.CLOUD) LibraryLookGrid(env, look, target)
                }
            }
            if (materials.size > 1) MaterialTargetPicker(env, stringResource(R.string.m3d_apply_to), "panel3d.lookTarget", shape, materials, target)
            val values = materials.firstOrNull { it[0].toInt() == target } ?: materials.firstOrNull() ?: return@Column
            val targets = if (target < 0) materials.map { it[0].toInt() }.toSet() else setOf(target)
            val local = store.detail?.localFrame(playhead)
            val keys = store.primaryKeys().filter { it.property == TrackProperty.MATERIAL_PARAM && it.effectIndex in targets }
            fun lookOf(param: Int): KeyframeLook = keys.filter { it.paramIndex == param }.let { ks ->
                if (ks.any { it.time == local }) KeyframeLook.KeyHere else if (ks.isNotEmpty()) KeyframeLook.Animated else KeyframeLook.None
            }
            MaterialSlider(env, stringResource(R.string.pn_t3d_metallic), values[2 + PARAM_METAL], PARAM_METAL, target, lookOf(PARAM_METAL), "panel3d.mat.metal")
            MaterialSlider(env, stringResource(R.string.pn_t3d_roughness), values[2 + PARAM_ROUGH], PARAM_ROUGH, target, lookOf(PARAM_ROUGH), "panel3d.mat.rough")
        }
    }
}

// --- Imagem -----------------------------------------------------------------------

@Composable
internal fun Image3DTab(env: PanelEnv, text: Text3DInfo?, shape: Shape3DInfo?) {
    when {
        text != null -> Page("panel3d.imageTab") { TextImage(env) }
        shape != null -> Page("panel3d.imageTab") { ShapeImage(env, shape) }
        else -> ModelTextureTab(env)
    }
}

@Composable
private fun TextImage(env: PanelEnv) {
    val store = env.store
    val has = remember(store.primary, store.detail, store.curveRevision) { store.hasText3DTexture() }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) store.setShapePartImage(-1, uri, textTexture = true)
    }
    AmGroup(stringResource(R.string.c3d_tab_image), "text3d.image") {
        ImagePickRow(has, "text3d.texture", { picker.launch(arrayOf("image/*")) }) { store.clearText3DTexture() }
    }
    KitNote(stringResource(R.string.c3d_image_hint))
}

@Composable
private fun ShapeImage(env: PanelEnv, shape: Shape3DInfo) {
    val store = env.store
    val layer = store.primary ?: return
    val part = store.shapePartOf(layer)
    Spacer(Modifier.height(kitSide(6.dp)))
    AmGroup(stringResource(R.string.c3d_tab_image), "shape3d.imageCard") {
    if (shape.partCount > 1) {
        val first = shape.colors.firstOrNull() ?: floatArrayOf(1f, 1f, 1f, 1f)
        val options = buildList {
            add(MaterialOption(-1, stringResource(R.string.shape3d_whole), rememberMaterialThumb(store, layer, 0, store.curveRevision),
                swatchColor(first[0], first[1], first[2]), "shape3d.image.all"))
            for (i in 0 until shape.partCount) {
                val c = shape.colors.getOrNull(i) ?: floatArrayOf(1f, 1f, 1f, 1f)
                add(MaterialOption(i, shapePartLabel(shape, i), rememberMaterialThumb(store, layer, i, store.curveRevision),
                    swatchColor(c[0], c[1], c[2]), "shape3d.image.part.$i"))
            }
        }
        MaterialPicker(stringResource(R.string.ui3d_tab_material), options, part, "shape3d.image.picker") { store.chooseShapePart(it) }
    }
    val has = if (part >= 0) shape.images.getOrElse(part) { false } else shape.images.any { it }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? -> if (uri != null) store.setShapePartImage(part, uri) }
    ImagePickRow(has, "shape3d.image", { picker.launch(arrayOf("image/*")) }) { store.clearShapePartImage(part) }
    // Uma camada da timeline (vídeo, texto…) cobre uma parte de cada vez; objeto de uma parte só: ela.
    val covered = if (part < 0 && shape.partCount == 1) 0 else part
    if (covered >= 0) {
        val c = shape.colors.getOrNull(covered) ?: floatArrayOf(1f, 1f, 1f, 1f)
        MaterialTextureRow(env, covered, swatchColor(c[0], c[1], c[2]), allowFile = false)
    } else KitHint(stringResource(R.string.c3d_image_part_hint))
    ShapePbrEntry(store, layer)
    }
}

/** "Escolher imagem" (ou Trocar · Remover): botões grandes; linhas no fluxo novo. */
@Composable
private fun ImagePickRow(has: Boolean, tag: String, onPick: () -> Unit, onClear: () -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) {
        AmNavRow(CupertinoGlyph.Photo, stringResource(if (has) R.string.shape3d_image_change else R.string.shape3d_image_pick), "$tag.pick", onClick = onPick)
        if (has) AmNavRow(CupertinoGlyph.Trash, stringResource(R.string.shape3d_image_clear), "$tag.clear", chevron = false, onClick = onClear)
        return
    }
    Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        ActionTile(CupertinoGlyph.Photo, stringResource(if (has) R.string.shape3d_image_change else R.string.shape3d_image_pick), "$tag.pick", false, Modifier.weight(1f), onPick)
        if (has) ActionTile(CupertinoGlyph.Trash, stringResource(R.string.shape3d_image_clear), "$tag.clear", false, Modifier.weight(1f), onClear)
    }
}

// --- Luz --------------------------------------------------------------------------

@Composable
internal fun Light3DTab(env: PanelEnv) {
    val store = env.store
    Page("panel3d.lightTab") {
        ObjectLightSection(env)
        KitGroup(stringResource(R.string.m3d_tab_shadow), "panel3d.shadow") { ObjectShadowSection(store) }
        KitGroup(stringResource(R.string.c3d_more), "panel3d.more") {
        InteriorToggle(store)
        val layer = store.primary
        if (layer != null && store.text3d == null && store.image3d == null) {
            val unlit = remember(layer, store.curveRevision, store.modelClipRevision, store.detail) { store.modelUnlitColors(layer) }
            Box(Modifier.testTag("panel3d.material.unlit")) {
                ToggleLine(stringResource(R.string.c3d_unlit), unlit) { if (store.detail?.locked != true) store.setModelUnlitColors(layer, it) }
            }
        }
        Spacer(Modifier.height(kitSide(6.dp)))
        NavRow3D(CupertinoGlyph.Lightbulb, stringResource(R.string.s3d_env_title), "panel3d.openScene",
            stringResource(R.string.c3d_open_scene_hint).takeIf { !com.aurea.aurea.editor.amFlowOn }) { Element3DRequest.face = Face3D.Scene }
        }
    }
}

/**
 * MOSTRAR INTERIOR (dupla face): as faces de dentro do objeto aparecem com a
 * mesma textura — a câmera que entra no cubo vê o lado de dentro. Ligado por
 * padrão nas formas 3D prontas; modelo importado e texto 3D começam desligados.
 */
@Composable
private fun InteriorToggle(store: EditorStore) {
    val on by remember(store) { derivedStateOf { store.modelInterior } }
    val current = on ?: return
    Box(Modifier.testTag("panel3d.interior")) {
        ToggleLine(stringResource(R.string.ui3d_show_interior), current) { store.setModelInterior(it) }
    }
}

/** Linha de cor do material do texto 3D com o ◆ ao lado (par do iOS `keyedColorRow`). */
@Composable
private fun KeyedColorLine(label: String, color: Color, look: KeyframeLook, keyTag: String, onKeyframe: () -> Unit, onClick: () -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) { AmColorRow(label, color, tag = keyTag, keyframe = look, onKey = onKeyframe, onClick = onClick); return }
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.weight(1f)) { ColorLine(label, color, onClick) }
        val action = stringResource(if (look == KeyframeLook.KeyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui)
        Box(
            Modifier.size(44.dp, 52.dp).testTag(keyTag).semantics { contentDescription = "$action · $label" }.tocavel(onClick = onKeyframe),
            contentAlignment = Alignment.Center,
        ) { com.aurea.aurea.ui.ds.KeyframeDiamondIcon(look, enabled = true) }
    }
}
