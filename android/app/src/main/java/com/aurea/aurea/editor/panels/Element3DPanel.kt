package com.aurea.aurea.editor.panels

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.uniqueListKeys
import com.aurea.aurea.state.Image3DField
import com.aurea.aurea.state.Text3DInfo
import com.aurea.aurea.state.Text3DPreset
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel

/**
 * PAINEL 3D (texto 3D, forma 3D, modelo importado e câmera), em poucas ABAS:
 *
 *  - Ambiente (a 1ª nos objetos; 0.3.6 refeito em seções — Scene3DEnvironment.kt):
 *    Céu e fundo (estúdio ou HDRI, fundo 360°), Luz ambiente (intensidade,
 *    giro, exposição) e Chão e sombra. Só o que é de ambiente.
 *  - Render (0.3.6): qualidade, tone map e bloom da cena 3D inteira.
 *  - Material: materiais prontos (amostras), cor, metálico e rugosidade; a
 *    superfície e o resto ficam em "Avançado", fechado. Forma 3D: cor por
 *    parte. Modelo: os materiais do arquivo, cada um com a TEXTURA (arquivo ou
 *    camada da timeline). Seção Objeto: sombras e interior (eram do ambiente).
 *  - Câmera e luz: só Ambiente e Render (a cena, não um objeto).
 *  - Partes (forma 3D e modelo): escolher a parte e pôr um EFEITO nela —
 *    Animar parte 3D, Esconder partes 3D, Trocar textura 3D — como o Text 3D
 *    Layout faz no texto. Os ajustes e keyframes ficam no painel de Efeitos.
 *  - Forma e Animação (texto 3D): fonte, profundidade, chanfro; animação por letra.
 *  - MODELO IMPORTADO (13/11/2026, conceito do dono): Material (bolas dos visuais do
 *    modelo inteiro + Cor/Metal/Rugosidade/Opacidade com ◆) · Textura (modelo inteiro
 *    ou uma parte) · Animação (clipe + Evolução com ◆) · Sombra — Model3DPanel.kt.
 *
 * Toda linha de valor é a mesma [HumanRow] (rótulo, régua, valor, ↺ ao
 * padrão); interruptores são [ToggleLine]; cores, [ColorLine]. Nada mudou no
 * motor: cada controle chama o mesmo comando de antes.
 */
@Composable
internal fun Element3DPanel(env: PanelEnv) {
    val store = env.store
    val t3 by remember(store) { derivedStateOf { store.text3d } }
    // Câmera (8) e luz (9) não são objetos: só a cena (ambiente e render).
    val camera = store.detail?.kind == 8 || store.detail?.kind == 9
    val shape = if (camera) null else store.shape3d
    val text = if (camera) null else t3
    val image = if (camera) null else store.image3d
    // 1.1.5 Terreno 3D: Forma (gerar, esculpir, mapa de altura) e Material (por altura e inclinação).
    val terrain = if (camera) null else store.terrain.recipe?.takeIf { store.terrain.layer == store.primary }
    // 13/11/2026 (conceito do dono): o MODELO IMPORTADO é uma camada com um painel simples —
    // Material · Textura · Animação · Sombra (Model3DPanel.kt); o Esqueleto e a Cena 3D ficam
    // onde a F6 pôs.
    val imported = !camera && shape == null && text == null && image == null && terrain == null &&
        store.detail?.kind == com.aurea.aurea.ui.theme.LayerType.Model3D.kind
    val allTabs = when {
        camera -> listOf(Tab3D.Light, Tab3D.Render)
        terrain != null -> listOf(Tab3D.Shape, Tab3D.Material, Tab3D.Light, Tab3D.Render)
        image != null -> listOf(Tab3D.Material, Tab3D.Shape, Tab3D.Light, Tab3D.Render)
        text != null -> listOf(Tab3D.Material, Tab3D.Shape, Tab3D.Light, Tab3D.Anim, Tab3D.Render)
        // 0.3.6: modelo importado ganha a aba Esqueleto (AutoRig 3D, ossos, IK, Motion Capture).
        imported -> listOf(Tab3D.Material, Tab3D.Parts, Tab3D.Texture, Tab3D.Anim, Tab3D.Shadow, Tab3D.Rig, Tab3D.Light, Tab3D.Render)
        // 10/12/2026: a nuvem 3D abre no Céu (tipo, forma, luz, movimento e qualidade).
        shape?.kind == com.aurea.aurea.state.Shape3DCatalog.CLOUD ->
            listOf(Tab3D.Sky, Tab3D.Light, Tab3D.Material, Tab3D.Parts, Tab3D.Render)
        else -> listOf(Tab3D.Light, Tab3D.Material, Tab3D.Parts, Tab3D.Render)
    }
    var chosen by rememberSaveable { mutableIntStateOf(-1) }
    // 0.4.6: a Cena 3D abre o painel direto numa aba (Motion Capture → Esqueleto).
    androidx.compose.runtime.LaunchedEffect(Element3DRequest.tab) {
        Element3DRequest.tab?.let {
            if (it in allTabs) chosen = it.ordinal
            // Aba pedida fora do assunto atual: mostra tudo (nada fica inalcançável).
            if (Element3DRequest.face.tabsFor(imported)?.contains(it) == false) Element3DRequest.face = Face3D.All
        }
        Element3DRequest.tab = null
    }
    androidx.compose.runtime.DisposableEffect(Unit) { onDispose { Element3DRequest.face = Face3D.All } }
    // F6: só as abas do assunto pedido (Material · Objeto 3D · Rig · Cena 3D); vazio = todas.
    // Modelo importado: Cor e preenchimento e Editar abrem o painel do modelo (as quatro abas).
    val face = Element3DRequest.face
    val faceTabs = face.tabsFor(imported)?.let {
        // 1.1.6: o texto 3D também mostra a Luz (Luz do objeto com ◆), senão ela ficava inalcançável.
        if (text != null && face == Face3D.Material) it + Tab3D.Shape + Tab3D.Light else it
    }
    val tabs = allTabs.filter { faceTabs == null || it in faceTabs }.ifEmpty { allTabs }
    // Aurea PC (Cena 3D): o editor de propriedades de lá pede UMA aba, sem trilho nem coluna de abas.
    // (As Partes do modelo importado passaram para a Textura.)
    val only = LocalElement3DOnly.current
    // Editar do modelo importado abre na Animação; Cor e preenchimento, no Material.
    val opening = if (imported && face == Face3D.Object) Tab3D.Parts.takeIf { it in tabs } else null
    val tab = only?.takeIf { it in tabs } ?: tabs.firstOrNull { it.ordinal == chosen } ?: opening ?: tabs.first()
    Column(Modifier.fillMaxSize().testTag("panel3d")) {
      if (tabs.size > 1 && only == null) {
          PanelIconTabs(tabs.map { PanelIconTab(it.glyph, stringResource(it.label), "panel3d.tab.${it.name.lowercase()}") }, tabs.indexOf(tab),
              stringResource(R.string.ui3d_tabs)) { chosen = tabs[it].ordinal }
      }
      Row(Modifier.fillMaxWidth().weight(1f)) {
      if (only == null) {
      // Modelo importado: o ◆ da coluna marca a linha escolhida no Material/Textura/Animação (sem ◆ por linha).
      val keyed = imported && (tab == Tab3D.Material || tab == Tab3D.Texture || tab == Tab3D.Parts || tab == Tab3D.Anim)
      androidx.compose.runtime.LaunchedEffect(tab, store.primary) {
          val target = Model3DKeys.target
          val mine = when (tab) {
              Tab3D.Material -> target?.startsWith("panel3d.mat.") == true
              Tab3D.Texture, Tab3D.Parts -> target?.startsWith("panel3d.texture.") == true || target?.startsWith("panel3d.part.") == true
              Tab3D.Anim -> target?.startsWith("panel3d.anim.") == true
              else -> false
          }
          if (!keyed || !mine) Model3DKeys.clear()
      }
      LeftRail(onBack = env.onClose,
          keyframeLook = if (keyed) Model3DKeys.look else com.aurea.aurea.ui.ds.KeyframeLook.None,
          onKeyframe = if (keyed) Model3DKeys.toggle else null,
          curveAnimated = false, onCurve = null)
      Box(Modifier.width(0.7.dp).fillMaxHeight().background(AureaColors.ContentStrongLine))
      }
        // 13/11/2026 (pedido do dono: "os deslizantes tão muito compactos"): no 3D o rótulo fica
        // EM CIMA e a régua ocupa a largura toda, com a altura da régua normal do AUREA.
        // O Céu tem o próprio rolar (o cartão do efeito embaixo das fichas).
        if (tab == Tab3D.Sky) Box(Modifier.weight(1f).fillMaxHeight()) { CloudSkyTab(env) } else
        androidx.compose.runtime.CompositionLocalProvider(com.aurea.aurea.ui.ds.LocalParamRowStacked provides true) {
        Column(Modifier.weight(1f).fillMaxHeight().verticalScroll(remember(tab) { ScrollState(0) }).padding(bottom = 24.dp)) {
            // 0.5.4: texto 3D é pago. O que já está no projeto segue como um efeito pago já
            // aplicado (abre, edita, prévia e export iguais); sem o acesso, só o cadeado (Text3DGate).
            if (text != null && com.aurea.aurea.effects.Text3DGate.locked()) Text3DLockedNotice { store.hyperLockedPrompt = true }
            when (tab) {
                Tab3D.Material -> if (imported) ModelMaterialTab(env) else {
                    when {
                        terrain != null -> TerrainMaterialTab(env, terrain)
                        image != null -> Image3DMaterialTab(env, image)
                        text != null -> Text3DMaterialTab(env, text)
                        shape != null -> EnvSection(stringResource(R.string.panel_material), null) {
                            Shape3DSection(env, shape, Shape3DPage.Material)
                            if (shape.kind != com.aurea.aurea.state.Shape3DCatalog.CLOUD) {
                                store.primary?.let { ShapePbrEntry(store, it) }
                            }
                            // 0.3.6: a parte escolhida pode vir de uma camada da timeline
                            // (a imagem do arquivo continua na linha "Imagem" acima).
                            val part = store.shapePartOf(store.primary)
                            if (part >= 0) {
                                val c = shape.colors.getOrNull(part) ?: floatArrayOf(1f, 1f, 1f, 1f)
                                MaterialTextureRow(env, part, com.aurea.aurea.ui.ds.swatchColor(c[0], c[1], c[2]), allowFile = false)
                            }
                        }
                        else -> EnvSection(stringResource(R.string.panel_material), null) { ImportedMaterialSection(env) }
                    }
                    // 0.3.6: Objeto — projeta/recebe sombra (saíram do Ambiente) e o interior.
                    ObjectShadowSection(store)
                    Column(Modifier.padding(horizontal = 10.dp)) { InteriorToggle(store) }
                }
                Tab3D.Shape -> if (terrain != null) TerrainShapeTab(env, terrain) else if (image != null) Image3DShapeTab(env, image) else if (text != null) Text3DShapeTab(env, text)
                Tab3D.Light -> {
                    // 1.1.6: o texto 3D ganha a LUZ DO OBJETO (estúdio/HDR só dele) com ◆ em luz e
                    // reflexo, giro, altura e exposição — antes só o modelo importado tinha (aba Luz e sombra).
                    if (text != null) ObjectLightSection(env)
                    Environment3DTab(env)
                }
                Tab3D.Render -> Render3DTab(env)
                Tab3D.Anim -> if (imported) ModelAnimationTab(env)
                    else if (text != null) Box(Modifier.padding(10.dp)) { AnimChip(stringResource(R.string.la_animators), false) { env.onOpenAnimators() } }
                Tab3D.Texture -> if (imported) ModelTextureTab(env)
                // LUZ E SOMBRA do modelo (v76): projeta/recebe, o interior (dupla face) e a luz só
                // deste objeto (estúdio ou HDRI próprio, intensidade, giro e exposição).
                Tab3D.Shadow -> {
                    ObjectShadowSection(store)
                    Column(Modifier.padding(horizontal = 10.dp)) { InteriorToggle(store) }
                    ObjectLightSection(env)
                }
                Tab3D.Parts -> Column(Modifier.padding(horizontal = 10.dp)) { PartsTab(env, shape) }
                Tab3D.Rig -> Column(Modifier.padding(horizontal = 10.dp)) { Rig3DTab(env) }
                Tab3D.Sky -> Unit
            }
        }
        }
      }
    }
}

/**
 * EXPLOSÃO (`aurea.3d.explode`): o objeto 3D INTEIRO (modelo, forma ou texto 3D) em
 * pedaços — efeito do objeto, não de uma parte (por isso `addEffect`, não
 * `addPartEffect`, que gravaria a parte no 1º parâmetro). Uma vez por camada: já
 * aplicado, só abre os Efeitos. Pago (o motor decide, HyperEffectGate): sem o
 * acesso o cartão leva o cadeado e abre o paywall. Par do iOS: `Explode3DCard`
 * (Panel3DView.swift), id `panel3d.fx.explode`.
 */
@Composable
private fun Explode3DCard(env: PanelEnv) {
    val store = env.store
    val type = effectTypeId("aurea.3d.explode")
    val locked = com.aurea.aurea.effects.HyperEffectGate.locked(type)
    var paywall by remember { mutableStateOf(false) }
    val name = stringResource(R.string.fx3d_name_explode)
    Box(Modifier.fillMaxWidth().testTag("panel3d.fx.explode")) {
        ActionCard(name, stringResource(R.string.fx3d_desc_explode)) {
            when {
                store.effects.any { it.typeId == type } -> env.onOpenPanel(EditorPanel.Effects)
                locked -> paywall = true
                else -> {
                    store.addEffect(type)
                    env.onOpenPanel(EditorPanel.Effects)
                }
            }
        }
        if (locked) com.aurea.aurea.effects.HyperLockBadge(Modifier.align(Alignment.TopEnd).padding(6.dp))
    }
    if (paywall) com.aurea.aurea.hyper.PaywallDialog(com.aurea.aurea.hyper.PaidItem.effect(type), name) { paywall = false }
}

/** 0.5.4: o aviso do texto 3D sem o acesso (o par do selo da linha de um efeito pago já aplicado). */
@Composable
private fun Text3DLockedNotice(onOpen: () -> Unit) {
    val label = stringResource(R.string.text3d_locked_existing)
    Row(Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 6.dp).clip(RoundedCornerShape(10.dp))
        .background(AureaColors.SurfaceHigh).tocavel(onClick = onOpen).padding(10.dp)
        .testTag("text3d.locked").semantics(mergeDescendants = true) { contentDescription = label },
        verticalAlignment = Alignment.CenterVertically) {
        com.aurea.aurea.effects.HyperLockBadge()
        Spacer(Modifier.width(8.dp))
        Text(label, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
    }
}

/**
 * Aurea PC (Cena 3D): mostra só esta aba do painel 3D, sem o trilho da esquerda nem a
 * coluna de abas. Nulo (celular, tablet e o resto do PC): o painel de sempre.
 */
internal val LocalElement3DOnly = androidx.compose.runtime.compositionLocalOf<Tab3D?> { null }

/** Uma aba da faixa do inspetor. */
internal class PanelIconTab(val glyph: Char, val label: String, val tag: String)

@Composable
internal fun PanelIconTabs(tabs: List<PanelIconTab>, selected: Int, group: String, onSelect: (Int) -> Unit) {
    Box(Modifier.fillMaxWidth().semantics { contentDescription = group }) {
        InspectorTabs(
            tabs.map { PanelTab(it.tag, it.label, glyph = it.glyph, tag = it.tag) },
            tabs.getOrNull(selected)?.tag,
        ) { id -> tabs.indexOfFirst { it.tag == id }.takeIf { it >= 0 }?.let(onSelect) }
    }
}

/** 0.4.6: pedido de aba ao abrir o painel 3D (a Cena 3D pede o Esqueleto). */
internal object Element3DRequest {
    var tab by androidx.compose.runtime.mutableStateOf<Tab3D?>(null)
    /**
     * F6 (13/11/2026): qual assunto o painel 3D mostra — quem abre escolhe (Cor e
     * preenchimento → Material; Editar → Objeto 3D; Opções da luz e Cena 3D da câmera →
     * Cena 3D; Rig e mocap → Rig). Volta a [Face3D.All] quando o painel fecha.
     */
    var face by androidx.compose.runtime.mutableStateOf(Face3D.All)
}

/** F6: os quatro assuntos do 3D (um botão cada), em vez de 7 abas num painel só. */
internal enum class Face3D(val tabs: Set<Tab3D>?) {
    All(null),
    Material(setOf(Tab3D.Material, Tab3D.Texture, Tab3D.Shadow)),
    Object(setOf(Tab3D.Shape, Tab3D.Parts, Tab3D.Anim, Tab3D.Sky)),
    Rig(setOf(Tab3D.Rig)),
    Scene(setOf(Tab3D.Light, Tab3D.Render)),
    ;

    /**
     * 13/11/2026: no MODELO IMPORTADO, Material e Objeto 3D são o mesmo painel simples do
     * modelo (Material · Textura · Animação · Sombra, no máximo 4 abas); os outros assuntos
     * não mudam.
     */
    fun tabsFor(importedModel: Boolean): Set<Tab3D>? =
        if (importedModel) when (this) {
            Material -> setOf(Tab3D.Material, Tab3D.Texture, Tab3D.Shadow)
            Object -> setOf(Tab3D.Parts, Tab3D.Anim)
            else -> tabs
        } else tabs

    companion object {
        /** As abas do painel do modelo importado (Model3DPanel.kt). */
        val ModelTabs: Set<Tab3D> = setOf(Tab3D.Material, Tab3D.Parts, Tab3D.Texture, Tab3D.Anim, Tab3D.Shadow)
    }
}

/** As abas do painel 3D (a ordem é a da tela). */
internal enum class Tab3D(val label: Int, val glyph: Char) {
    Material(R.string.ui3d_tab_material, com.aurea.aurea.ui.theme.CupertinoGlyph.CubeFill),
    Shape(R.string.ui3d_tab_shape, com.aurea.aurea.ui.theme.CupertinoGlyph.Textformat),
    Light(R.string.sh_dock_environment, com.aurea.aurea.ui.theme.CupertinoGlyph.Lightbulb),
    Anim(R.string.ui3d_tab_anim, com.aurea.aurea.ui.theme.CupertinoGlyph.Sparkles),
    Parts(R.string.shape3d_parts, com.aurea.aurea.ui.theme.CupertinoGlyph.SquareOnSquare),
    Rig(R.string.rig3d_tab, com.aurea.aurea.ui.theme.CupertinoGlyph.PersonCropCircle),
    Render(R.string.env3d_tab_render, com.aurea.aurea.ui.theme.CupertinoGlyph.Camera),
    /** Modelo importado (13/11/2026): a imagem do modelo inteiro ou de uma parte. */
    Texture(R.string.fn_part_texture, com.aurea.aurea.ui.theme.CupertinoGlyph.Photo),
    /** Modelo importado: LUZ E SOMBRA (v76) — projeta/recebe sombra, o interior e a luz do objeto. */
    Shadow(R.string.m3d_tab_light_shadow, com.aurea.aurea.ui.theme.CupertinoGlyph.CircleLefthalfFill),
    /** Nuvem 3D (10/12/2026): o kit de céu — tipo, Sortear e o efeito Nuvem 3D. */
    Sky(R.string.cloud3d_tab, com.aurea.aurea.ui.theme.CupertinoGlyph.Drop),
}

/**
 * PARTES do objeto 3D: escolher a parte (forma 3D: as fichas de sempre, que
 * também levam o gizmo do palco; modelo: o nome de cada objeto do arquivo) e
 * pôr um EFEITO nela. Par do iOS (Element3DPanel.swift, `PartsTab`).
 */
@Composable
private fun PartsTab(env: PanelEnv, shape: com.aurea.aurea.state.Shape3DInfo?) {
    val store = env.store
    var modelPart by rememberSaveable(store.primary) { mutableIntStateOf(0) }
    Box(Modifier.testTag("panel3d.fx.spacing")) {
        ActionCard(stringResource(R.string.fx3d_name_spacing), stringResource(R.string.fx3d_desc_spacing)) {
            val type = effectTypeId("aurea.3d.spacing")
            if (store.effects.none { it.typeId == type }) store.addEffect(type, listOfNotNull(store.primary))
            env.onOpenPanel(EditorPanel.Effects)
        }
    }
    Spacer(Modifier.height(6.dp))
    if (shape != null) {
        Shape3DSection(env, shape, Shape3DPage.Shape)
    } else {
        // O modelo importado tem as abas Textura (Parts3DEditor.kt) e Animação (Model3DPanel.kt);
        // isto sobra para um objeto 3D sem forma pronta que não é modelo importado.
        val names = remember(store.primary, store.curveRevision) { store.modelPartNames(includeJoints = true) }
        if (names.isNotEmpty()) {
            Parts3DEditor(env, names, animationOnly = true)
            Spacer(Modifier.height(8.dp))
            Explode3DCard(env)
            return
        }
    }
    val part = if (shape != null) store.shapePartOf(store.primary).coerceAtLeast(0) else modelPart
    Spacer(Modifier.height(6.dp))
    KitHint(stringResource(R.string.fx3d_parts_hint))
    Spacer(Modifier.height(8.dp))
    val add: (String) -> Unit = { key -> if (store.addPartEffect(key, part)) env.onOpenPanel(EditorPanel.Effects) }
    Box(Modifier.testTag("panel3d.fx.part_transform")) {
        ActionCard(stringResource(R.string.fx3d_name_part_transform), stringResource(R.string.fx3d_desc_part_transform)) { add("aurea.3d.part_transform") }
    }
    Spacer(Modifier.height(6.dp))
    Box(Modifier.testTag("panel3d.fx.part_hide")) {
        ActionCard(stringResource(R.string.fx3d_name_part_hide), stringResource(R.string.fx3d_desc_part_hide)) { add("aurea.3d.part_hide") }
    }
    Spacer(Modifier.height(6.dp))
    Box(Modifier.testTag("panel3d.fx.part_texture")) {
        ActionCard(stringResource(R.string.fx3d_name_part_texture), stringResource(R.string.fx3d_desc_part_texture)) { add("aurea.3d.part_texture") }
    }
    Spacer(Modifier.height(6.dp))
    Explode3DCard(env)
    if (shape != null) {
        Spacer(Modifier.height(6.dp))
        ActionCard(stringResource(R.string.shape3d_layout_effect), stringResource(R.string.shape3d_layout_hint)) {
            val type = effectTypeId("aurea.shape3d.layout")
            if (store.effects.none { e -> e.typeId == type }) store.addEffect(type)
            env.onOpenPanel(EditorPanel.Effects)
        }
        // Animações prontas por parte (entrada/saída/loop).
        Text3DAnimSection(env, parts = true)
    }
}

/** Controle segmentado: cada aba divide a largura; a acesa usa o destaque. */
// --- Texto 3D -----------------------------------------------------------------

/** Cor da amostra de cada material pronto (a mesma ordem do motor). */
private val PresetSwatch = mapOf(
    Text3DPreset.Chrome to Color(0xFFF2F4F9),
    Text3DPreset.Gold to Color(0xFFFFC457),
    Text3DPreset.Brushed to Color(0xFFC7C9CC),
    Text3DPreset.Glossy to Color(0xFFE61A1F),
    Text3DPreset.Matte to Color(0xFFD9D9DB),
    Text3DPreset.Neon to Color(0xFF1AFFD9),
    Text3DPreset.CinematicMetal to Color(0xFFA8ADB8),
    Text3DPreset.Puffy to Color(0xFFFF73B8),
    Text3DPreset.Retro80 to Color(0xFFBF1A9E),
    Text3DPreset.NeonEdge to Color(0xFFFF33D9),
    Text3DPreset.Block to Color(0xFFFFD133),
    Text3DPreset.Ice to Color(0xFFC7EBFF),
    Text3DPreset.Stone to Color(0xFF8C8780),
    Text3DPreset.RoseGold to Color(0xFFFAAD99),
    Text3DPreset.Cartoon to Color(0xFFF57391),
    Text3DPreset.InkPoster to Color(0xFFFFFFFF),
)

private val FinishLabels = listOf(
    R.string.ui3d_finish_smooth, R.string.ui3d_finish_brushed, R.string.ui3d_finish_scratched,
    R.string.ui3d_finish_hammered, R.string.ui3d_finish_weathered,
)

@Composable
private fun Text3DMaterialTab(env: PanelEnv, info: Text3DInfo) {
    val store = env.store
    val hasTexture = remember(store.primary, store.detail, store.curveRevision) { store.hasText3DTexture() }
    val texturePicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) store.setShapePartImage(-1, uri, textTexture = true)
    }
    EnvSection(stringResource(R.string.ui3d_ready_materials), null) {
    ChipRow {
        (listOf(Text3DPreset.CinematicMetal) + Text3DPreset.values().filter { it != Text3DPreset.CinematicMetal }).forEach { preset ->
            // A bola de estúdio do material (o motor calcula; até chegar, a cor chapada).
            val thumb = rememberPresetThumb(store, preset.ordinal)
            val label = stringResource(preset.labelRes)
            val title = if (preset == Text3DPreset.InkPoster) "$label · ${stringResource(R.string.hyper_title)}" else label
            SwatchChip(title, PresetSwatch[preset] ?: Color.White, thumb,
                Modifier.testTag("text3d.materialPreset.${preset.ordinal}")) {
                store.applyText3DPreset(preset)
            }
        }
    }
    }
    // 0.5.4 Cartoon: cel chapado + contorno — os controles PBR não valem nele.
    if (info.cartoon) {
        Text3DCartoonSection(env, info)
        return
    }
    MetalMaterialSection(env)
    // 1.1.6: ◆ do material (cor, metal, rugosidade e as regiões) — trilhas MaterialParam da malha.
    // Com keyframe, a linha mostra o valor no cabeçote e a régua grava no keyframe (motor).
    val keys = remember(store.primary, store.detail, store.curveRevision, store.playhead, info) { store.queryText3DMaterialKeys() }
    val none = com.aurea.aurea.ui.ds.KeyframeLook.None
    val colorLook = text3dKeyLook(keys, 0)
    val color = if (keys != null && colorLook != none) floatArrayOf(keys[6], keys[7], keys[8], 1f) else info.color
    val metalLook = text3dKeyLook(keys, 1)
    val roughLook = text3dKeyLook(keys, 2)
    val sideLook = text3dKeyLook(keys, 3)
    val bevelColorLook = text3dKeyLook(keys, 4)
    val bevelColor = if (keys != null && bevelColorLook != none) floatArrayOf(keys[12], keys[13], keys[14], 1f) else info.bevelColor
    val bevelMetalLook = text3dKeyLook(keys, 5)
    EnvSection(stringResource(R.string.panel_material), null) {
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(R.string.env3d_texture), modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp)))
        Box(Modifier.testTag("text3d.texture.pick")) {
            KitChip(stringResource(if (hasTexture) R.string.shape3d_image_change else R.string.shape3d_image_pick), on = hasTexture) {
                texturePicker.launch(arrayOf("image/*"))
            }
        }
        if (hasTexture) Box(Modifier.testTag("text3d.texture.clear")) {
            KitChip(stringResource(R.string.shape3d_image_clear), on = false) { store.clearText3DTexture() }
        }
    }
    KeyedColorLine(stringResource(R.string.panel_cor), com.aurea.aurea.ui.ds.swatchColor(color[0], color[1], color[2]),
        colorLook, "text3d.material.color.key", onKeyframe = { store.toggleText3DMaterialKey(0) }) {
        store.beginGesture("cor do texto 3D")
        env.openColor(ColorRequest(color.copyOf(), onChange = { r, g, b, _ ->
            store.text3d?.let { store.setText3D(it.copy(color = floatArrayOf(r, g, b, 1f)), lazy = true) }
        }, onDone = { store.endGesture() }))
    }
    T3DRow(env, stringResource(R.string.pn_t3d_metallic), if (metalLook != none && keys != null) keys[9] else info.metallic, 1f, 0f, "metalico",
        keyframe = metalLook, onKeyframe = { store.toggleText3DMaterialKey(1) }, keyTag = "text3d.material.metallic.key") { t, v -> t.copy(metallic = v) }
    T3DRow(env, stringResource(R.string.pn_t3d_roughness), if (roughLook != none && keys != null) keys[10] else info.roughness, 1f, 0.35f, "rugosidade",
        keyframe = roughLook, onKeyframe = { store.toggleText3DMaterialKey(2) }, keyTag = "text3d.material.roughness.key") { t, v -> t.copy(roughness = v) }
    KitHint(stringResource(R.string.t3d_material_keys_hint))
    }
    EnvSection(stringResource(R.string.ui3d_finish), null, startOpen = false) {
        ChipRow {
            FinishLabels.forEachIndexed { index, res ->
                KitChip(stringResource(res), on = info.surfaceFinish == index) {
                    store.text3d?.let { store.setText3D(it.copy(surfaceFinish = index)) }
                }
            }
        }
        T3DRow(env, stringResource(R.string.pn_t3d_specular), info.specular, 1f, 1f, "especular") { t, v -> t.copy(specular = v) }
        ColorLine(stringResource(R.string.pn_t3d_emissive), com.aurea.aurea.ui.ds.swatchColor(info.emissive[0], info.emissive[1], info.emissive[2])) {
            store.beginGesture("emissao do texto 3D")
            env.openColor(ColorRequest(info.emissive.copyOf(), onChange = { r, g, b, _ ->
                store.text3d?.let { store.setText3D(it.copy(emissive = floatArrayOf(r, g, b)), lazy = true) }
            }, onDone = { store.endGesture() }))
        }
        T3DRow(env, stringResource(R.string.pn_t3d_emissive_strength), info.emissiveStrength, 8f, 1f, "forca da emissao", step = 2f) { t, v ->
            t.copy(emissiveStrength = v)
        }
        ToggleLine(stringResource(R.string.pn_t3d_regions), info.regionMaterials) { on ->
            store.text3d?.let { store.setText3D(it.copy(regionMaterials = on)) }
        }
        if (info.regionMaterials) {
            // Frente = a cor acima. Aqui vão a lateral e o chanfro.
            T3DRow(env, stringResource(R.string.pn_t3d_region_side), if (sideLook != none && keys != null) keys[11] else info.sideRoughness, 1f, 0.35f,
                "rugosidade da lateral", keyframe = sideLook, onKeyframe = { store.toggleText3DMaterialKey(3) },
                keyTag = "text3d.material.sideRoughness.key") { t, v ->
                t.copy(sideRoughness = v)
            }
            KeyedColorLine(stringResource(R.string.pn_t3d_region_bevel), com.aurea.aurea.ui.ds.swatchColor(bevelColor[0], bevelColor[1], bevelColor[2]),
                bevelColorLook, "text3d.material.bevelColor.key", onKeyframe = { store.toggleText3DMaterialKey(4) }) {
                store.beginGesture("cor do chanfro")
                env.openColor(ColorRequest(bevelColor.copyOf(), onChange = { r, g, b, _ ->
                    store.text3d?.let { store.setText3D(it.copy(bevelColor = floatArrayOf(r, g, b, 1f)), lazy = true) }
                }, onDone = { store.endGesture() }))
            }
            T3DRow(env, stringResource(R.string.pn_t3d_metallic) + " · " + stringResource(R.string.pn_t3d_region_bevel),
                if (bevelMetalLook != none && keys != null) keys[15] else info.bevelMetallic, 1f, 0f,
                "metalico do chanfro", keyframe = bevelMetalLook, onKeyframe = { store.toggleText3DMaterialKey(5) },
                keyTag = "text3d.material.bevelMetallic.key") { t, v -> t.copy(bevelMetallic = v) }
        }
    }
}

/**
 * 0.5.4 CARTOON: frente, lateral (automática = tom mais escuro da frente),
 * brilho e o contorno (cor e largura em px da composição, com ◆ — trilha
 * TrackProperty::Text3DOutline). A regra mora no motor (Text3D.cpp).
 */
@Composable
private fun Text3DCartoonSection(env: PanelEnv, info: Text3DInfo) {
    val store = env.store
    val playhead = store.playhead
    val outline = remember(store.primary, store.detail, store.curveRevision, playhead, info) { store.queryText3DOutline() }
    fun look(v: Float) = when {
        v >= 1.5f -> com.aurea.aurea.ui.ds.KeyframeLook.KeyHere
        v >= 0.5f -> com.aurea.aurea.ui.ds.KeyframeLook.Animated
        else -> com.aurea.aurea.ui.ds.KeyframeLook.None
    }
    val widthLook = look(outline?.getOrNull(4) ?: 0f)
    val colorLook = look(outline?.getOrNull(5) ?: 0f)
    val width = outline?.getOrNull(0) ?: info.outlineWidth
    val ink = if (outline != null) floatArrayOf(outline[1], outline[2], outline[3], 1f) else info.outlineColor
    EnvSection(stringResource(R.string.pn_t3d_preset_cartoon), null) {
        ColorLine(stringResource(R.string.panel_cor), com.aurea.aurea.ui.ds.swatchColor(info.color[0], info.color[1], info.color[2])) {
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
            ColorLine(stringResource(R.string.t3d_cartoon_side), com.aurea.aurea.ui.ds.swatchColor(info.toonSideColor[0], info.toonSideColor[1], info.toonSideColor[2])) {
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
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.weight(1f).testTag("text3d.cartoon.outlineColor")) {
                ColorLine(stringResource(R.string.t3d_cartoon_outline_color), com.aurea.aurea.ui.ds.swatchColor(ink[0], ink[1], ink[2])) {
                    store.beginGesture("cor do contorno")
                    env.openColor(ColorRequest(ink.copyOf(), onChange = { r, g, b, _ ->
                        store.setText3DOutlineColor(r, g, b, keyed = colorLook != com.aurea.aurea.ui.ds.KeyframeLook.None)
                    }, onDone = { store.endGesture() }))
                }
            }
            val colorLabel = stringResource(R.string.t3d_cartoon_outline_color)
            val action = stringResource(if (colorLook == com.aurea.aurea.ui.ds.KeyframeLook.KeyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui)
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
                onValue = { store.setText3DOutlineWidth(it, keyed = widthLook != com.aurea.aurea.ui.ds.KeyframeLook.None, lazy = true) },
                onEnd = { store.endGesture() },
                onCommit = { v ->
                    store.beginGesture(widthGesture)
                    store.setText3DOutlineWidth(v, keyed = widthLook != com.aurea.aurea.ui.ds.KeyframeLook.None)
                    store.endGesture()
                },
                keyframe = widthLook,
                onKeyframe = { store.toggleText3DOutlineKey(0) },
                keyTag = "text3d.cartoon.outlineWidth.key",
            )
        }
        KitHint(stringResource(R.string.t3d_cartoon_hint))
    }
}

@Composable
private fun Text3DShapeTab(env: PanelEnv, info: Text3DInfo) {
    val store = env.store
    var fontsOpen by remember { mutableStateOf(false) }
    val importFont = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
        store.importFonts(uris, forText3d = true)
    }
    EnvSection(stringResource(R.string.ui3d_text), null) {
    ChipRow {
        KitChip(stringResource(R.string.t3d_font), on = false) { store.loadFonts(); fontsOpen = true }
        KitChip(stringResource(R.string.t3d_import_font), on = false) { importFont.launch(arrayOf("font/*", "application/octet-stream", "*/*")) }
    }
    Column(Modifier.fillMaxWidth().padding(top = 8.dp)) {
        Text(stringResource(R.string.panel_alinhamento), style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp)))
        Spacer(Modifier.height(4.dp))
        Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            listOf(0 to R.string.panel_esquerda, 1 to R.string.panel_centro, 2 to R.string.panel_direita).forEach { (a, label) ->
                KitChip(stringResource(label), on = info.alignment == a) { store.text3d?.let { store.setText3D(it.copy(alignment = a)) } }
            }
        }
    }
    }
    if (fontsOpen) AlertDialog(
        onDismissRequest = { fontsOpen = false },
        title = { Text(stringResource(R.string.t3d_font)) },
        text = {
            LazyColumn(Modifier.heightIn(max = 400.dp)) {
                item { TextButton(onClick = { store.text3d?.let { store.setText3D(it.copy(fontPath = "")) }; fontsOpen = false }) { Text(stringResource(R.string.t3d_default_font)) } }
                // 1.0.6: várias faces no mesmo arquivo (variável, .ttc) repetiam a chave e fechavam o app.
                val fonts = store.fonts
                val fontKeys = uniqueListKeys(fonts) { it.path }
                items(fonts.size, key = { fontKeys[it] }) { i ->
                    val font = fonts[i]
                    TextButton(onClick = { store.text3d?.let { store.setText3D(it.copy(fontPath = font.path)) }; fontsOpen = false }) {
                        // A importada volta do motor como "docs:…" (caminho portátil), como no iOS.
                        val chosen = info.fontPath == font.path ||
                            (info.fontPath.startsWith("docs:") && font.path.replace('\\', '/').endsWith("/" + info.fontPath.removePrefix("docs:")))
                        Text("${font.family} ${font.style}", color = if (chosen) AureaColors.Accent else AureaColors.Text)
                    }
                }
            }
        },
        confirmButton = { TextButton(onClick = { fontsOpen = false }) { Text(stringResource(R.string.t3d_close)) } },
    )
    EnvSection(
        stringResource(R.string.t3d_helix_layout),
        stringResource(R.string.t3d_helix_hint),
        Modifier.testTag("text3d.helix"),
        on = info.helix,
        onSwitch = { on -> store.text3d?.let { store.setText3D(it.copy(helix = on)) } },
    ) {
        T3DRow(env, stringResource(R.string.t3d_helix_radius), info.helixRadius, 24f, 2.25f,
            "raio da hélice", step = 5f, min = .25f) { t, v -> t.copy(helixRadius = v) }
        T3DRow(env, stringResource(R.string.t3d_helix_turns), info.helixTurns, 8f, 1.5f,
            "voltas da hélice", step = .1f, decimals = 2, min = .25f, factor = 1f, unit = "") { t, v ->
            t.copy(helixTurns = v)
        }
        T3DRow(env, stringResource(R.string.t3d_helix_pitch), info.helixPitch, 12f, 1.1f,
            "altura por volta", step = 5f, min = -12f) { t, v -> t.copy(helixPitch = v) }
        T3DRow(env, stringResource(R.string.t3d_helix_phase), info.helixPhase, 360f, 0f,
            "ângulo inicial", step = 3f, min = -360f, factor = 1f, unit = "°") { t, v ->
            t.copy(helixPhase = v)
        }
    }
    EnvSection(
        stringResource(R.string.t3d_tube_style),
        null,
        Modifier.testTag("text3d.tube"),
        on = info.tubular,
        onSwitch = { on -> store.text3d?.let { store.setText3D(it.copy(tubular = on)) } },
    ) {
        T3DRow(env, stringResource(R.string.t3d_tube_radius), info.tubeRadius, .25f, .045f,
            "raio do tubo", step = .2f, decimals = 1, min = .008f) { t, v -> t.copy(tubeRadius = v) }
    }
    if (!info.tubular) {
        EnvSection(stringResource(R.string.ui3d_extrusion), null) {
            // 100 % = a altura da letra (a malha é gerada de novo a cada passo).
            T3DRow(env, stringResource(R.string.pn_depth), info.depth, 3f, 0.25f, "profundidade do texto 3D", step = 0.5f) { t, v -> t.copy(depth = v) }
            KitHint(stringResource(R.string.ui3d_depth_hint))
        }
        // O chanfro é GEOMETRIA: frente/fundo recuados e o anel do chanfro.
        EnvSection(stringResource(R.string.pn_t3d_bevel), null, on = info.bevel, onSwitch = { on -> store.text3d?.let { store.setText3D(it.copy(bevel = on)) } }) {
            T3DRow(env, stringResource(R.string.pn_t3d_bevel_width), info.bevelWidth, 0.2f, 0.02f, "chanfro", step = 0.05f, decimals = 1) { t, v ->
                t.copy(bevelWidth = v)
            }
            T3DRow(env, stringResource(R.string.pn_t3d_bevel_depth), info.bevelDepth, 0.2f, 0.02f, "chanfro", step = 0.05f, decimals = 1) { t, v ->
                t.copy(bevelDepth = v)
            }
            T3DRow(env, stringResource(R.string.pn_t3d_bevel_roundness), info.bevelRoundness, 1f, 1f, "arredondamento") { t, v -> t.copy(bevelRoundness = v) }
            Row(Modifier.fillMaxWidth().height(48.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.pn_t3d_bevel_segments), modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp)))
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    listOf(1, 2, 3, 5, 8).forEach { n ->
                        KitChip("$n", on = info.bevelSegments == n) { store.text3d?.let { store.setText3D(it.copy(bevelSegments = n)) } }
                    }
                }
            }
        }
    }
    Box(Modifier.padding(10.dp)) {
    ActionCard(stringResource(R.string.ui3d_deform_letters), null) {
        val type = effectTypeId("aurea.text3d.layout")
        if (store.effects.none { it.typeId == type }) store.addEffect(type)
        env.onOpenPanel(EditorPanel.Effects)
    }
    }
    Box(Modifier.padding(horizontal = 10.dp)) { Explode3DCard(env) }
}

@Composable
private fun Image3DMaterialTab(env: PanelEnv, f: FloatArray) {
    val store = env.store
    EnvSection(stringResource(R.string.ui3d_ready_materials), null) {
        ChipRow {
            // O Cartoon é só do texto 3D (o motor recusa na Imagem 3D).
            (listOf(Text3DPreset.CinematicMetal) + Text3DPreset.values().filter { it != Text3DPreset.CinematicMetal && it != Text3DPreset.Cartoon && it != Text3DPreset.InkPoster }).forEach { preset ->
                val thumb = rememberPresetThumb(store, preset.ordinal)
                SwatchChip(stringResource(preset.labelRes), PresetSwatch[preset] ?: Color.White, thumb,
                    Modifier.testTag("image3d.materialPreset.${preset.ordinal}")) {
                    store.applyImage3DPreset(preset)
                }
            }
        }
    }
    // A cor da frente é a própria imagem.
    EnvSection(stringResource(R.string.image3d_front), null) {
        I3DRow(env, stringResource(R.string.pn_t3d_metallic), f, Image3DField.FRONT_METALLIC, 1f, 0f, "metalico da frente")
        I3DRow(env, stringResource(R.string.pn_t3d_roughness), f, Image3DField.FRONT_ROUGHNESS, 1f, 0.45f, "rugosidade da frente")
    }
    Image3DRegion(env, stringResource(R.string.pn_t3d_region_side), f, Image3DField.SIDE)
    Image3DRegion(env, stringResource(R.string.pn_t3d_region_bevel), f, Image3DField.BEVEL_REGION)
    Image3DRegion(env, stringResource(R.string.image3d_back), f, Image3DField.BACK)
}

@Composable
private fun Image3DRegion(env: PanelEnv, title: String, f: FloatArray, at: Int) {
    val store = env.store
    EnvSection(title, null) {
        ColorLine(stringResource(R.string.panel_cor), com.aurea.aurea.ui.ds.swatchColor(f[at], f[at + 1], f[at + 2])) {
            store.beginGesture("cor da imagem 3D")
            env.openColor(ColorRequest(floatArrayOf(f[at], f[at + 1], f[at + 2], 1f), onChange = { r, g, b, _ ->
                store.setImage3D(lazy = true) { it[at] = r; it[at + 1] = g; it[at + 2] = b }
            }, onDone = { store.endGesture() }))
        }
        I3DRow(env, stringResource(R.string.pn_t3d_metallic), f, at + 3, 1f, 0f, "metalico da imagem 3D")
        I3DRow(env, stringResource(R.string.pn_t3d_roughness), f, at + 4, 1f, 0.35f, "rugosidade da imagem 3D")
    }
}

@Composable
private fun Image3DShapeTab(env: PanelEnv, f: FloatArray) {
    val store = env.store
    EnvSection(stringResource(R.string.ui3d_extrusion), null) {
        I3DRow(env, stringResource(R.string.pn_depth), f, Image3DField.DEPTH, 2f, 0.14f, "profundidade da imagem 3D")
        KitHint(stringResource(R.string.image3d_depth_hint))
    }
    EnvSection(stringResource(R.string.image3d_silhouette), null) {
        I3DRow(env, stringResource(R.string.image3d_threshold), f, Image3DField.THRESHOLD, 0.95f, 0.5f, "corte do alfa")
        KitHint(stringResource(R.string.image3d_threshold_hint))
    }
    EnvSection(stringResource(R.string.pn_t3d_bevel), null, on = f[Image3DField.BEVEL] >= 0.5f,
        onSwitch = { on -> store.setImage3D { it[Image3DField.BEVEL] = if (on) 1f else 0f } }) {
        I3DRow(env, stringResource(R.string.pn_t3d_bevel_width), f, Image3DField.BEVEL_WIDTH, 0.1f, 0.012f, "chanfro", step = 0.05f, decimals = 1)
        I3DRow(env, stringResource(R.string.pn_t3d_bevel_depth), f, Image3DField.BEVEL_DEPTH, 0.1f, 0.012f, "chanfro", step = 0.05f, decimals = 1)
        I3DRow(env, stringResource(R.string.pn_t3d_bevel_roundness), f, Image3DField.BEVEL_ROUNDNESS, 1f, 1f, "arredondamento")
        Row(Modifier.fillMaxWidth().height(48.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.pn_t3d_bevel_segments), modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp)))
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                listOf(1, 2, 3, 5, 8).forEach { n ->
                    KitChip("$n", on = f[Image3DField.BEVEL_SEGMENTS].toInt() == n) { store.setImage3D { it[Image3DField.BEVEL_SEGMENTS] = n.toFloat() } }
                }
            }
        }
    }
}

/** Linha da receita da Imagem 3D em % (como [T3DRow]). */
@Composable
private fun I3DRow(env: PanelEnv, label: String, f: FloatArray, field: Int, max: Float, default: Float, gesture: String, step: Float = 0.5f, decimals: Int = 0) {
    val store = env.store
    HumanRow(
        env, label, f[field] * 100f, step, 0f, max * 100f, "%", decimals, default * 100f,
        onStart = { store.beginGesture(gesture) },
        onValue = { v -> store.setImage3D(lazy = true) { it[field] = v / 100f } },
        onEnd = { store.endGesture() },
        onCommit = { v ->
            store.beginGesture(gesture)
            store.setImage3D { it[field] = v / 100f }
            store.endGesture()
        },
    )
}

/**
 * Uma linha de valor do texto 3D (por padrão 1 = 100 %): arrasto em passos leves
 * (`lazy`, a malha acompanha) e um passo de desfazer por gesto; teclado e ↺
 * gravam o valor inteiro.
 */
@Composable
private fun T3DRow(
    env: PanelEnv,
    label: String,
    value: Float,
    max: Float,
    default: Float,
    gesture: String,
    step: Float = 0.5f,
    decimals: Int = 0,
    min: Float = 0f,
    factor: Float = 100f,
    unit: String = "%",
    keyframe: com.aurea.aurea.ui.ds.KeyframeLook = com.aurea.aurea.ui.ds.KeyframeLook.None,
    onKeyframe: (() -> Unit)? = null,
    keyTag: String = "",
    apply: (Text3DInfo, Float) -> Text3DInfo,
) {
    val store = env.store
    HumanRow(
        env, label, value * factor, step, min * factor, max * factor, unit, decimals, default * factor,
        onStart = { store.beginGesture(gesture) },
        onValue = { v -> store.text3d?.let { store.setText3D(apply(it, v / factor), lazy = true) } },
        onEnd = { store.endGesture() },
        onCommit = { v ->
            store.beginGesture(gesture)
            store.text3d?.let { store.setText3D(apply(it, v / factor)) }
            store.endGesture()
        },
        keyframe = keyframe,
        onKeyframe = onKeyframe,
        keyTag = keyTag,
    )
}

/** ◆ do material do texto 3D (0 não, 1 animada, 2 aqui; Engine::query_text3d_material_keys). */
private fun text3dKeyLook(keys: FloatArray?, row: Int): com.aurea.aurea.ui.ds.KeyframeLook = when {
    (keys?.getOrNull(row) ?: 0f) >= 1.5f -> com.aurea.aurea.ui.ds.KeyframeLook.KeyHere
    (keys?.getOrNull(row) ?: 0f) >= 0.5f -> com.aurea.aurea.ui.ds.KeyframeLook.Animated
    else -> com.aurea.aurea.ui.ds.KeyframeLook.None
}

/** Linha de cor do material do texto 3D com o ◆ ao lado (par do iOS `keyedColorRow`). */
@Composable
private fun KeyedColorLine(label: String, color: Color, look: com.aurea.aurea.ui.ds.KeyframeLook, keyTag: String,
                           onKeyframe: () -> Unit, onClick: () -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.weight(1f)) { ColorLine(label, color, onClick) }
        val action = stringResource(if (look == com.aurea.aurea.ui.ds.KeyframeLook.KeyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui)
        Box(
            Modifier.size(44.dp, 52.dp).testTag(keyTag).semantics { contentDescription = "$action · $label" }
                .tocavel(onClick = onKeyframe),
            contentAlignment = Alignment.Center,
        ) { com.aurea.aurea.ui.ds.KeyframeDiamondIcon(look, enabled = true) }
    }
}

/** Chip com a bola do material (miniatura do motor; a cor chapada enquanto ela não chega). */
@Composable
private fun SwatchChip(label: String, swatch: Color, thumb: ImageBitmap?, modifier: Modifier = Modifier, onClick: () -> Unit) {
    Row(
        modifier.height(40.dp).clip(RoundedCornerShape(9.dp)).background(AureaColors.Chip)
            .tocavel(shrink = 1f, onClick = onClick).padding(start = 5.dp, end = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        MaterialBall(thumb, swatch, 30.dp)
        Spacer(Modifier.width(7.dp))
        Text(label, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp, color = AureaColors.Text)))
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
    Spacer(Modifier.height(6.dp))
    Box(Modifier.testTag("panel3d.interior")) {
        ToggleLine(stringResource(R.string.ui3d_show_interior), current) { store.setModelInterior(it) }
    }
    KitHint(stringResource(R.string.ui3d_show_interior_hint))
    Spacer(Modifier.height(10.dp))
}

// --- Modelo importado -----------------------------------------------------------

@Composable
private fun ImportedMaterialSection(env: PanelEnv) {
    val store = env.store
    // Reading detail/curve revision subscribes to playback, edits and undo.
    val detail = store.detail
    val revision = store.curveRevision
    val materials = remember(detail, revision) { store.queryMaterials() }
    var selected by remember(store.primary) { mutableStateOf(0) }
    // FBX/OBJ com textura/.mtl que não veio junto: o mesmo "Importar texturas" do import.
    val missingTextures = remember(detail, revision) { store.selectedModelMissingTextures() }
    if (missingTextures > 0) {
        Row(Modifier.fillMaxWidth().height(48.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.model_textures_missing, missingTextures), modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.sp)))
            KitChip(stringResource(R.string.model_textures_title), on = false) { store.askModelTextures() }
        }
    }
    if (materials.isEmpty()) return
    val current = materials.firstOrNull { it[0].toInt() == selected } ?: materials.first()
    val index = current[0].toInt()
    val layer = store.primary
    ChipRow {
        materials.forEach { material ->
            val id = material[0].toInt()
            // Bola do material de verdade (cor, metal, rugosidade e a textura do
            // arquivo), não só o nome; refeita quando a revisão ou os valores mudam.
            val thumb = if (layer != null) rememberMaterialThumb(store, layer, id, revision to material.contentHashCode()) else null
            val fallback = Color(material[2].coerceIn(0f, 1f), material[3].coerceIn(0f, 1f), material[4].coerceIn(0f, 1f))
            MaterialChip(stringResource(R.string.i18n_material_n, id + 1), on = id == index, thumb = thumb, fallback = fallback,
                modifier = Modifier.testTag("panel3d.material.$id")) { selected = id }
        }
    }
    // 0.3.6: a TEXTURA do material escolhido, direto aqui (arquivo ou timeline).
    MaterialTextureRow(env, index, Color(current[2].coerceIn(0f, 1f), current[3].coerceIn(0f, 1f), current[4].coerceIn(0f, 1f)))
    Spacer(Modifier.height(6.dp))
    AureaPropertyPanel(store, "material", current.copyOfRange(2, 8), index,
        onOpenCurve = { env.onOpenPanel(EditorPanel.Curve) })
}
