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
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.tocavel

/**
 * PAINEL 3D (texto 3D, imagem 3D, forma 3D, modelo importado, câmera e luz), refeito em
 * 16/12/2026. Cada botão da camada abre um ASSUNTO ([Face3D]) com poucas abas:
 *
 *  - Cor 3D (Color3DPanel.kt): Visual · Cor · Imagem · Luz, iguais em todo objeto.
 *  - Ambiente 3D (Scene3DEnvironment.kt): Prontos · Luz · Chão · Efeitos · Qualidade.
 *  - Objeto 3D: forma, partes (com a posição e os efeitos de parte), animação, céu da nuvem.
 *  - Rig: esqueleto e mocap do modelo importado.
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
    val cloud = shape?.kind == com.aurea.aurea.state.Shape3DCatalog.CLOUD
    // 16/12/2026: todo objeto 3D tem as MESMAS abas de cor (Visual · Cor · Imagem · Luz) e a cena
    // tem as dela (Prontos · Luz · Chão · Efeitos · Qualidade).
    val objectTabs = when {
        camera -> emptyList()
        terrain != null -> listOf(Tab3D.Shape, Tab3D.Material)
        image != null -> listOf(Tab3D.Look, Tab3D.Material, Tab3D.Shadow, Tab3D.Shape)
        // O Cartoon não usa imagem.
        text != null -> if (text.cartoon) listOf(Tab3D.Look, Tab3D.Material, Tab3D.Shadow, Tab3D.Shape)
            else listOf(Tab3D.Look, Tab3D.Material, Tab3D.Texture, Tab3D.Shadow, Tab3D.Shape)
        // 0.3.6: modelo importado ganha a aba Esqueleto (AutoRig 3D, ossos, IK, Motion Capture).
        imported -> listOf(Tab3D.Look, Tab3D.Material, Tab3D.Texture, Tab3D.Shadow, Tab3D.Parts, Tab3D.Anim, Tab3D.Rig)
        // 10/12/2026: a nuvem 3D abre no Céu (tipo, forma, luz, movimento e qualidade).
        cloud -> listOf(Tab3D.Sky, Tab3D.Material, Tab3D.Shadow, Tab3D.Parts)
        else -> listOf(Tab3D.Look, Tab3D.Material, Tab3D.Texture, Tab3D.Shadow, Tab3D.Parts)
    }
    val allTabs = objectTabs + SceneTabs3D
    // A aba pedida vale já na 1ª composição: lida só no efeito, a escolha pelo assunto passava na frente.
    var chosen by rememberSaveable { mutableIntStateOf(Element3DRequest.tab?.ordinal ?: -1) }
    // 0.4.6: a Cena 3D abre o painel direto numa aba (Motion Capture → Esqueleto).
    androidx.compose.runtime.LaunchedEffect(Element3DRequest.tab) {
        Element3DRequest.tab?.let {
            if (it in allTabs) chosen = it.ordinal
            // Aba pedida fora do assunto atual: vai para o assunto dela.
            // (A nuvem e o terreno não têm Material: ficam no assunto pedido.)
            if (Element3DRequest.face.tabs?.contains(it) != true && (it != Tab3D.Look || it in allTabs)) Element3DRequest.face = Face3D.of(it)
        }
        Element3DRequest.tab = null
    }
    androidx.compose.runtime.DisposableEffect(Unit) { onDispose { Element3DRequest.face = Face3D.All } }
    // Celular e tablet (31/12/2026): um painel só, sem caixas, com todas as abas do objeto e a Cena.
    if (com.aurea.aurea.ui.ds.LocalAureaMin.current && LocalElement3DOnly.current == null) {
        Element3DMinPanel(env, objectTabs, text, image, shape, terrain, imported, chosen) { chosen = it }
        return
    }
    // F6: só as abas do assunto pedido (Cor 3D · Objeto 3D · Rig · Ambiente 3D). Aberto sem assunto:
    // a câmera e a luz mostram o ambiente; um objeto, a cor dele.
    androidx.compose.runtime.LaunchedEffect(Element3DRequest.face, camera) {
        if (Element3DRequest.face == Face3D.All && Element3DRequest.tab == null) Element3DRequest.face = if (camera) Face3D.Scene else Face3D.Material
    }
    val face = Element3DRequest.face.let { if (it != Face3D.All) it else if (camera) Face3D.Scene else Face3D.Material }
    // O texto 3D leva a Forma junto (o Editar dele é o teclado).
    val faceTabs = face.tabs.orEmpty().let { if (text != null && face == Face3D.Material) it + Tab3D.Shape else it }
    val tabs = allTabs.filter { it in faceTabs }.ifEmpty { if (camera) SceneTabs3D else objectTabs }
    // Aurea PC (Cena 3D): o editor de propriedades de lá pede UMA aba, sem trilho nem coluna de abas.
    val only = LocalElement3DOnly.current
    val tab = only?.takeIf { it in allTabs } ?: tabs.firstOrNull { it.ordinal == chosen } ?: tabs.first()
    // 19/12/2026 (UI v2): a moldura dos parâmetros do Alight Motion — trilho ‹ ◆ à esquerda, cartões
    // no meio e as abas numa coluna de ícones à direita. O Aurea PC e o visual antigo seguem abaixo.
    if (com.aurea.aurea.editor.amFlowOn && only == null) {
        androidx.compose.runtime.LaunchedEffect(tab, store.primary) { Model3DKeys.clear() }
        androidx.compose.runtime.DisposableEffect(Unit) { onDispose { Model3DKeys.clear() } }
        AmParams {
            val frameTabs = tabs.map {
                PanelTab(it.name, stringResource(if (it == Tab3D.Material && terrain != null) R.string.ui3d_tab_material else it.label),
                    glyph = it.glyph, tag = "panel3d.tab.${it.name.lowercase()}")
            }
            val pickTab: (String) -> Unit = { id -> tabs.firstOrNull { it.name == id }?.let { chosen = it.ordinal } }
            // O Céu da nuvem é o efeito Nuvem 3D: o ◆ e a curva do trilho são os dele.
            if (tab == Tab3D.Sky && store.effects.any { it.typeId == effectTypeId(CLOUD3D_KEY) }) CloudSkyTab(env, FxHost(frameTabs, tab.name, pickTab) {})
            else PanelFrame(
                rail = PanelRail(onBack = env.onClose, keyframeLook = Model3DKeys.look, onKeyframe = Model3DKeys.toggle),
                modifier = Modifier.testTag("panel3d"),
                tabs = frameTabs,
                selectedTab = tab.name,
                onTab = pickTab,
                scrollContent = false,
            ) {
                if (tab == Tab3D.Sky) CloudSkyTab(env)
                else Column(Modifier.fillMaxSize().verticalScroll(remember(tab) { ScrollState(0) }).padding(horizontal = 6.dp).padding(bottom = 24.dp)) {
                    Tab3DContent(env, tab, objectTabs, null, text, image, shape, terrain, imported)
                }
            }
        }
        return
    }
    Column(Modifier.fillMaxSize().testTag("panel3d")) {
      if (tabs.size > 1 && only == null) {
          PanelIconTabs(tabs.map { PanelIconTab(it.glyph, stringResource(if (it == Tab3D.Material && terrain != null) R.string.ui3d_tab_material else it.label), "panel3d.tab.${it.name.lowercase()}") }, tabs.indexOf(tab),
              stringResource(R.string.ui3d_tabs)) { chosen = tabs[it].ordinal }
      }
      Row(Modifier.fillMaxWidth().weight(1f)) {
      if (only == null) {
      // Modelo e forma 3D: o ◆ da coluna marca a linha escolhida na Cor (e na Imagem/Partes/Animação do modelo).
      val keyed = (imported && (tab == Tab3D.Material || tab == Tab3D.Texture || tab == Tab3D.Parts || tab == Tab3D.Anim)) ||
          (shape != null && !cloud && tab == Tab3D.Material)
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
        // EM CIMA e a régua ocupa a largura toda. 18/12/2026: linha enxuta — rótulo e valor numa
        // linha de texto, sem a pílula e a caixa grande (LocalParamRowMinimal).
        // O Céu tem o próprio rolar (o cartão do efeito embaixo das fichas).
        if (tab == Tab3D.Sky) Box(Modifier.weight(1f).fillMaxHeight()) { CloudSkyTab(env) } else
        androidx.compose.runtime.CompositionLocalProvider(com.aurea.aurea.ui.ds.LocalParamRowStacked provides true,
            com.aurea.aurea.ui.ds.LocalParamRowMinimal provides true) {
        Column(Modifier.weight(1f).fillMaxHeight().verticalScroll(remember(tab) { ScrollState(0) }).padding(bottom = 24.dp)) {
            Tab3DContent(env, tab, objectTabs, only, text, image, shape, terrain, imported)
        }
        }
      }
    }
}

/** O conteúdo de uma aba do painel 3D (as duas molduras usam o mesmo). */
@Composable
internal fun Tab3DContent(
    env: PanelEnv, tab: Tab3D, objectTabs: List<Tab3D>, only: Tab3D?, text: Text3DInfo?, image: FloatArray?,
    shape: com.aurea.aurea.state.Shape3DInfo?, terrain: FloatArray?, imported: Boolean,
) {
    val store = env.store
    // 0.5.4: texto 3D é pago. O que já está no projeto segue como um efeito pago já
    // aplicado (abre, edita, prévia e export iguais); sem o acesso, só o cadeado (Text3DGate).
    if (text != null && com.aurea.aurea.effects.Text3DGate.locked()) Text3DLockedNotice { store.hyperLockedPrompt = true }
    when (tab) {
        Tab3D.Look -> Look3DTab(env, text, image, shape)
        Tab3D.Material -> when {
            terrain != null -> { TerrainMaterialTab(env, terrain); Light3DTab(env) }
            // O Aurea PC tem uma aba só para o material: lá as quatro vêm em sequência.
            only != null -> {
                if (Tab3D.Look in objectTabs) Look3DTab(env, text, image, shape)
                Color3DTab(env, text, image, shape)
                if (Tab3D.Texture in objectTabs) Image3DTab(env, text, shape)
                if (Tab3D.Shadow in objectTabs) Light3DTab(env)
            }
            else -> Color3DTab(env, text, image, shape)
        }
        Tab3D.Texture -> Image3DTab(env, text, shape)
        Tab3D.Shadow -> Light3DTab(env)
        Tab3D.Shape -> {
            if (terrain != null) TerrainShapeTab(env, terrain) else if (image != null) Image3DShapeTab(env, image)
            else if (text != null) {
                Text3DShapeTab(env, text)
                Box(Modifier.padding(kitSide(10.dp))) { ActionCard(stringResource(R.string.la_animators), null) { env.onOpenAnimators() } }
            }
        }
        Tab3D.Mood -> SceneMoodTab(env)
        Tab3D.Light -> SceneLightTab(env)
        Tab3D.Floor -> SceneFloorTab(env)
        Tab3D.Fx -> SceneEffectsTab(env)
        Tab3D.Render -> SceneQualityTab(env)
        Tab3D.Anim -> if (imported) ModelAnimationTab(env)
        Tab3D.Parts -> Column(Modifier.padding(horizontal = kitSide(10.dp))) { PartsTab(env, shape) }
        Tab3D.Rig -> Column(Modifier.padding(horizontal = kitSide(10.dp))) { Rig3DTab(env) }
        Tab3D.Sky -> Unit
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
        // No jeito do AM a linha acaba numa seta: o cadeado fica antes dela, não por cima.
        val am = com.aurea.aurea.ui.ds.LocalAmParams.current
        if (locked) com.aurea.aurea.effects.HyperLockBadge(if (am) Modifier.align(Alignment.CenterEnd).padding(end = 38.dp) else Modifier.align(Alignment.TopEnd).padding(6.dp))
    }
    if (paywall) com.aurea.aurea.hyper.PaywallDialog(com.aurea.aurea.hyper.PaidItem.effect(type), name) { paywall = false }
}

/** 0.5.4: o aviso do texto 3D sem o acesso (o par do selo da linha de um efeito pago já aplicado). */
@Composable
internal fun Text3DLockedNotice(onOpen: () -> Unit) {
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
    // 18/12/2026: no painel 3D, controle segmentado (Panel3DStyle.kt).
    if (true) { Segmented3DTabs(tabs, selected, group, onSelect); return }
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
     * preenchimento → Cor 3D; Editar → Objeto 3D; Ambiente 3D, Opções da luz e a câmera →
     * Ambiente 3D; Rig e mocap → Rig). Volta a [Face3D.All] quando o painel fecha.
     */
    var face by androidx.compose.runtime.mutableStateOf(Face3D.All)
}

/** F6: os quatro assuntos do 3D (um botão cada), em vez de todas as abas num painel só. */
internal enum class Face3D(val tabs: Set<Tab3D>?) {
    /** Sem assunto pedido: o painel escolhe (câmera e luz → a cena; objeto → a cor dele). */
    All(null),
    /** Cor 3D (Color3DPanel.kt): as mesmas quatro abas em todo objeto. */
    Material(setOf(Tab3D.Look, Tab3D.Material, Tab3D.Texture, Tab3D.Shadow)),
    Object(setOf(Tab3D.Shape, Tab3D.Parts, Tab3D.Anim, Tab3D.Sky)),
    Rig(setOf(Tab3D.Rig)),
    /** Ambiente 3D (Scene3DEnvironment.kt). */
    Scene(setOf(Tab3D.Mood, Tab3D.Light, Tab3D.Floor, Tab3D.Fx, Tab3D.Render)),
    ;

    companion object {
        /** O assunto que tem a aba [tab]. */
        fun of(tab: Tab3D): Face3D = entries.first { it.tabs?.contains(tab) == true }
    }
}

/** As abas do painel 3D. A ordem na tela é a das listas (`objectTabs` e [SceneTabs3D]). */
internal enum class Tab3D(val label: Int, val glyph: Char) {
    /** Visual: as bolas dos materiais prontos. */
    Look(R.string.m3d_look, com.aurea.aurea.ui.theme.CupertinoGlyph.CubeFill),
    /** Cor (no terreno: o material por altura e inclinação). */
    Material(R.string.panel_cor, com.aurea.aurea.ui.theme.CupertinoGlyph.Drop),
    Shape(R.string.ui3d_tab_shape, com.aurea.aurea.ui.theme.CupertinoGlyph.Textformat),
    Anim(R.string.ui3d_tab_anim, com.aurea.aurea.ui.theme.CupertinoGlyph.Sparkles),
    Parts(R.string.shape3d_parts, com.aurea.aurea.ui.theme.CupertinoGlyph.SquareOnSquare),
    Rig(R.string.rig3d_tab, com.aurea.aurea.ui.theme.CupertinoGlyph.PersonCropCircle),
    /** Imagem: a foto, o vídeo ou a camada que cobre o objeto. */
    Texture(R.string.c3d_tab_image, com.aurea.aurea.ui.theme.CupertinoGlyph.Photo),
    /** Luz do objeto, sombra e interior. */
    Shadow(R.string.s3d_tab_light, com.aurea.aurea.ui.theme.CupertinoGlyph.CircleLefthalfFill),
    /** Nuvem 3D (10/12/2026): o kit de céu — tipo, Sortear e o efeito Nuvem 3D. */
    Sky(R.string.cloud3d_tab, com.aurea.aurea.ui.theme.CupertinoGlyph.Drop),
    // Ambiente 3D:
    Mood(R.string.s3d_tab_moods, com.aurea.aurea.ui.theme.CupertinoGlyph.SquareOnSquare),
    Light(R.string.s3d_tab_light, com.aurea.aurea.ui.theme.CupertinoGlyph.Lightbulb),
    Floor(R.string.s3d_tab_floor, com.aurea.aurea.ui.theme.CupertinoGlyph.ArrowDownToLine),
    Fx(R.string.s3d_tab_fx, com.aurea.aurea.ui.theme.CupertinoGlyph.Sparkles),
    Render(R.string.s3d_tab_quality, com.aurea.aurea.ui.theme.CupertinoGlyph.Camera),
}

/** As abas do Ambiente 3D, na ordem da tela. */
internal val SceneTabs3D = listOf(Tab3D.Mood, Tab3D.Light, Tab3D.Floor, Tab3D.Fx, Tab3D.Render)

/**
 * PARTES do objeto 3D: escolher a parte (forma 3D: as fichas de sempre, que
 * também levam o gizmo do palco; modelo: o nome de cada objeto do arquivo) e
 * pôr um EFEITO nela. Par do iOS (Element3DPanel.swift, `PartsTab`).
 */
@Composable
private fun PartsTab(env: PanelEnv, shape: com.aurea.aurea.state.Shape3DInfo?) {
    val store = env.store
    var modelPart by rememberSaveable(store.primary) { mutableIntStateOf(0) }
    ModelPlaceRow(env)
    val am = com.aurea.aurea.ui.ds.LocalAmParams.current
    if (!am) Box(Modifier.testTag("panel3d.fx.spacing")) {
        ActionCard(stringResource(R.string.fx3d_name_spacing), stringResource(R.string.fx3d_desc_spacing)) {
            val type = effectTypeId("aurea.3d.spacing")
            if (store.effects.none { it.typeId == type }) store.addEffect(type, listOfNotNull(store.primary))
            env.onOpenPanel(EditorPanel.Effects)
        }
    }
    Spacer(Modifier.height(6.dp))
    if (shape != null) {
        Shape3DSection(env, shape)
    } else {
        // O modelo importado tem as abas Textura (Parts3DEditor.kt) e Animação (Model3DPanel.kt);
        // isto sobra para um objeto 3D sem forma pronta que não é modelo importado.
        val names = remember(store.primary, store.curveRevision) { store.modelPartNames(includeJoints = true) }
        if (names.isNotEmpty()) {
            Parts3DEditor(env, names, animationOnly = true)
            Spacer(Modifier.height(8.dp))
            Explode3DCard(env)
            Scene3DToolsCard(env)
            return
        }
    }
    if (am) {
        // Jeito do Alight Motion: as partes em cima, os efeitos delas num cartão recolhido.
        val chosenPart = if (shape != null) store.shapePartOf(store.primary).coerceAtLeast(0) else modelPart
        val effect: (String) -> Unit = { key -> if (store.addPartEffect(key, chosenPart)) env.onOpenPanel(EditorPanel.Effects) }
        val whole: (String) -> Unit = { key ->
            val type = effectTypeId(key)
            if (store.effects.none { it.typeId == type }) store.addEffect(type, listOfNotNull(store.primary))
            env.onOpenPanel(EditorPanel.Effects)
        }
        if (shape != null) Text3DAnimSection(env, parts = true)
        Scene3DToolsCard(env)
        AmCard(stringResource(R.string.panel_efeitos), tag = "panel3d.partEffects", startOpen = false) {
            AmNavRow(null, stringResource(R.string.fx3d_name_part_transform), "panel3d.fx.part_transform") { effect("aurea.3d.part_transform") }
            AmNavRow(null, stringResource(R.string.fx3d_name_part_hide), "panel3d.fx.part_hide") { effect("aurea.3d.part_hide") }
            AmNavRow(null, stringResource(R.string.fx3d_name_part_texture), "panel3d.fx.part_texture") { effect("aurea.3d.part_texture") }
            AmNavRow(null, stringResource(R.string.fx3d_name_spacing), "panel3d.fx.spacing") { whole("aurea.3d.spacing") }
            if (shape != null) AmNavRow(null, stringResource(R.string.shape3d_layout_effect), "panel3d.fx.layout") { whole("aurea.shape3d.layout") }
            Explode3DCard(env)
        }
        return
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
    Scene3DToolsCard(env)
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

// --- Texto 3D -----------------------------------------------------------------

/** Cor da amostra de cada material pronto (a mesma ordem do motor). */
internal val Text3DPresetSwatch = mapOf(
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
    Text3DPreset.Glow to Color(0xFFB9CBFA),
    Text3DPreset.GlowBlock to Color(0xFF3D70F2),
)

/** Segmentos do chanfro oferecidos (texto e imagem 3D). */
private val BevelSegments = listOf(1, 2, 3, 5, 8)

internal val FinishLabels = listOf(
    R.string.ui3d_finish_smooth, R.string.ui3d_finish_brushed, R.string.ui3d_finish_scratched,
    R.string.ui3d_finish_hammered, R.string.ui3d_finish_weathered,
)

@Composable
private fun Text3DShapeTab(env: PanelEnv, info: Text3DInfo) {
    val store = env.store
    var fontsOpen by remember { mutableStateOf(false) }
    val importFont = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
        store.importFonts(uris, forText3d = true)
    }
    EnvSection(stringResource(R.string.ui3d_text), null) {
        // 18/12/2026: a fonte atual à vista; alinhamento num controle segmentado.
        val fontName = info.fontPath.takeIf { it.isNotEmpty() }
            ?.substringAfterLast('/')?.substringAfterLast('\\')?.substringAfterLast(':')?.substringBeforeLast('.')
            ?: stringResource(R.string.t3d_default_font)
        NavRow3D(CupertinoGlyph.Textformat, stringResource(R.string.t3d_font), "text3d.font", fontName) {
            store.loadFonts(); fontsOpen = true
        }
        NavRow3D(CupertinoGlyph.Plus, stringResource(R.string.t3d_import_font), "text3d.importFont") {
            importFont.launch(arrayOf("font/*", "application/octet-stream", "*/*"))
        }
        ChoiceLine3D(stringResource(R.string.panel_alinhamento)) {
            Segment3D(listOf(stringResource(R.string.panel_esquerda), stringResource(R.string.panel_centro), stringResource(R.string.panel_direita)),
                info.alignment, "text3d.align") { a -> store.text3d?.let { store.setText3D(it.copy(alignment = a)) } }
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
            KitNote(stringResource(R.string.ui3d_depth_hint))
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
            ChoiceLine3D(stringResource(R.string.pn_t3d_bevel_segments)) {
                Segment3D(BevelSegments.map { "$it" }, BevelSegments.indexOf(info.bevelSegments), "text3d.bevelSegments") { i ->
                    store.text3d?.let { store.setText3D(it.copy(bevelSegments = BevelSegments[i])) }
                }
            }
        }
    }
    Box(Modifier.padding(horizontal = kitSide(10.dp)).padding(top = kitSide(12.dp))) {
    ActionCard(stringResource(R.string.ui3d_deform_letters), null) {
        val type = effectTypeId("aurea.text3d.layout")
        if (store.effects.none { it.typeId == type }) store.addEffect(type)
        env.onOpenPanel(EditorPanel.Effects)
    }
    }
    Box(Modifier.padding(horizontal = kitSide(10.dp))) { Explode3DCard(env) }
    Box(Modifier.padding(horizontal = kitSide(10.dp))) { Scene3DToolsCard(env) }
}

@Composable
private fun Image3DShapeTab(env: PanelEnv, f: FloatArray) {
    val store = env.store
    EnvSection(stringResource(R.string.ui3d_extrusion), null) {
        I3DRow(env, stringResource(R.string.pn_depth), f, Image3DField.DEPTH, 2f, 0.14f, "profundidade da imagem 3D")
        KitNote(stringResource(R.string.image3d_depth_hint))
    }
    EnvSection(stringResource(R.string.image3d_silhouette), null) {
        I3DRow(env, stringResource(R.string.image3d_threshold), f, Image3DField.THRESHOLD, 0.95f, 0.5f, "corte do alfa")
        KitNote(stringResource(R.string.image3d_threshold_hint))
    }
    EnvSection(stringResource(R.string.pn_t3d_bevel), null, on = f[Image3DField.BEVEL] >= 0.5f,
        onSwitch = { on -> store.setImage3D { it[Image3DField.BEVEL] = if (on) 1f else 0f } }) {
        I3DRow(env, stringResource(R.string.pn_t3d_bevel_width), f, Image3DField.BEVEL_WIDTH, 0.1f, 0.012f, "chanfro", step = 0.05f, decimals = 1)
        I3DRow(env, stringResource(R.string.pn_t3d_bevel_depth), f, Image3DField.BEVEL_DEPTH, 0.1f, 0.012f, "chanfro", step = 0.05f, decimals = 1)
        I3DRow(env, stringResource(R.string.pn_t3d_bevel_roundness), f, Image3DField.BEVEL_ROUNDNESS, 1f, 1f, "arredondamento")
        ChoiceLine3D(stringResource(R.string.pn_t3d_bevel_segments)) {
            Segment3D(BevelSegments.map { "$it" }, BevelSegments.indexOf(f[Image3DField.BEVEL_SEGMENTS].toInt()), "image3d.bevelSegments") { i ->
                store.setImage3D { it[Image3DField.BEVEL_SEGMENTS] = BevelSegments[i].toFloat() }
            }
        }
    }
}

/** Linha da receita da Imagem 3D em % (como [T3DRow]). */
@Composable
internal fun I3DRow(env: PanelEnv, label: String, f: FloatArray, field: Int, max: Float, default: Float, gesture: String, step: Float = 0.5f, decimals: Int = 0) {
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
internal fun T3DRow(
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


