package com.aurea.aurea.editor

import android.content.Context
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext

// =============================================================================
// 1.1.5: Personalizar o app (Ajustes › Geral › Personalizar o app).
//
// O usuário reordena e esconde os botões da barra de adicionar, da grade da
// camada escolhida e da barra de reprodução, escolhe o tamanho dos botões e se
// os nomes aparecem sob os ícones. Fica no aparelho (SharedPreferences
// `aurea.customize`; no iOS, UserDefaults com as MESMAS chaves e ids).
//
// Esquema versionado: cada seção guarda a ordem como lista de ids. Ao ler, id
// desconhecido (botão que saiu) é ignorado e id que falta (botão novo de uma
// versão futura) entra na posição padrão, logo depois do vizinho que o precede
// na ordem padrão. Sem nada salvo, o layout é EXATAMENTE o de hoje.
// =============================================================================

/** Tamanho dos botões das docas (barra de adicionar e grade da camada). */
internal enum class ButtonSize(val key: String, val scale: Float) {
    Compact("compact", 0.85f),
    Normal("normal", 1f),
    Large("large", 1.18f);

    companion object {
        fun of(key: String?): ButtonSize = entries.firstOrNull { it.key == key } ?: Normal
    }
}

/** Uma fileira de botões: a ordem (todos os ids conhecidos) e os escondidos. */
internal data class ButtonOrder(val order: List<String>, val hidden: Set<String> = emptySet()) {
    /** Os ids à vista, na ordem do usuário. */
    val visible: List<String> get() = order.filter { it !in hidden }

    fun isDefault(defaults: List<String>): Boolean = order == defaults && hidden.isEmpty()

    /** Sobe ([delta] = −1) ou desce (+1) um id; fora dos limites não muda nada. */
    fun move(id: String, delta: Int): ButtonOrder {
        val from = order.indexOf(id)
        val to = from + delta
        if (from < 0 || to !in order.indices) return this
        return copy(order = order.toMutableList().apply { add(to, removeAt(from)) })
    }

    /** Leva [id] para o lugar de [target] (vizinho na lista à vista; arrastar e setas). */
    fun moveTo(id: String, target: String): ButtonOrder = moveIndex(order.indexOf(id), order.indexOf(target))

    /** Move do índice [from] para [to]. */
    fun moveIndex(from: Int, to: Int): ButtonOrder {
        if (from !in order.indices || to !in order.indices || from == to) return this
        return copy(order = order.toMutableList().apply { add(to, removeAt(from)) })
    }

    /** Mostra ou esconde; os [locked] (o ▶) nunca escondem e o último à vista não sai. */
    fun setVisible(id: String, show: Boolean, locked: Set<String> = emptySet()): ButtonOrder = when {
        show -> copy(hidden = hidden - id)
        id in locked || id !in order -> this
        visible.size <= 1 && id in visible -> this
        else -> copy(hidden = hidden + id)
    }

    /** Ordena [items] (os que a camada tem) pela ordem do usuário e tira os escondidos. */
    fun <T> arrange(items: List<T>, idOf: (T) -> String): List<T> {
        val rank = order.withIndex().associate { (i, id) -> id to i }
        return items.filter { idOf(it) !in hidden }
            .sortedBy { rank[idOf(it)] ?: Int.MAX_VALUE }
    }
}

internal data class AppCustomization(
    val addBar: ButtonOrder = ButtonOrder(ADD_BAR_DEFAULT),
    val layerTools: ButtonOrder = ButtonOrder(LAYER_TOOLS_DEFAULT),
    val transport: ButtonOrder = transportStart(),
    val buttonSize: ButtonSize = ButtonSize.Normal,
    val showLabels: Boolean = true,
) {
    val addBarDefault get() = addBar.isDefault(ADD_BAR_DEFAULT)
    val layerToolsDefault get() = layerTools.isDefault(LAYER_TOOLS_DEFAULT)
    val transportDefault get() = transport == transportStart()
    val looksDefault get() = buttonSize == ButtonSize.Normal && showLabels
    val isDefault get() = addBarDefault && layerToolsDefault && transportDefault && looksDefault

    /** As chaves gravadas (todas texto, iguais às do iOS). */
    fun encode(): Map<String, String> = mapOf(
        KEY_SCHEMA to SCHEMA_VERSION.toString(),
        KEY_ADD_ORDER to addBar.order.joinToString(","),
        KEY_ADD_HIDDEN to addBar.hidden.sorted().joinToString(","),
        KEY_TOOLS_ORDER to layerTools.order.joinToString(","),
        KEY_TOOLS_HIDDEN to layerTools.hidden.sorted().joinToString(","),
        KEY_TRANSPORT_ORDER to transport.order.joinToString(","),
        KEY_TRANSPORT_HIDDEN to transport.hidden.sorted().joinToString(","),
        KEY_SIZE to buttonSize.key,
        KEY_LABELS to if (showLabels) "1" else "0",
    )

    companion object {
        /** Versão do esquema gravado. Subir só se o formato mudar (ids novos NÃO precisam). */
        const val SCHEMA_VERSION = 1
        const val PREFS = "aurea.customize"
        const val KEY_SCHEMA = "schema"
        const val KEY_ADD_ORDER = "addBar.order"
        const val KEY_ADD_HIDDEN = "addBar.hidden"
        const val KEY_TOOLS_ORDER = "layerTools.order"
        const val KEY_TOOLS_HIDDEN = "layerTools.hidden"
        const val KEY_TRANSPORT_ORDER = "transport.order"
        const val KEY_TRANSPORT_HIDDEN = "transport.hidden"
        const val KEY_SIZE = "buttonSize"
        const val KEY_LABELS = "showLabels"
        val KEYS = listOf(KEY_SCHEMA, KEY_ADD_ORDER, KEY_ADD_HIDDEN, KEY_TOOLS_ORDER, KEY_TOOLS_HIDDEN,
            KEY_TRANSPORT_ORDER, KEY_TRANSPORT_HIDDEN, KEY_SIZE, KEY_LABELS)

        /** A barra de adicionar de hoje (30/12/2026): `ADD_BAR_TABS`, Câmera 3D, Nulo e Legendas. */
        val ADD_BAR_DEFAULT = listOf(
            "Shape", "Media", "Audio", "Text", "Element", "Mockups", "Model3D", "Camera3D", "Null", "Captions",
        )

        /**
         * A grade da camada: os `LayerSlot.tag` numa ordem que contém a de TODOS os
         * tipos de [layerPanelSpec] (ordenar por ela não muda a grade padrão).
         */
        val LAYER_TOOLS_DEFAULT = listOf(
            "colorFill", "live2d", "mockup", "ungroup", "borderShadow", "environment", "blendOpacity", "mask", "moveTransform", "motionSculpt",
            "edit", "presets", "cutTransition", "effects", "lyricEdits", "cameraSculpt",
        )

        /** A barra de reprodução de hoje (18/12: a qualidade do preview em tempo real fica depois do ↷). */
        val TRANSPORT_DEFAULT = listOf("undo", "redo", "quality", "previous", "play", "next", "marker", "copyPaste", "viewModes")

        /** O ▶ fica sempre à vista. */
        val TRANSPORT_LOCKED = setOf("play")

        /**
         * UI v2 no toque (19/12/2026, imagem do dono): os sete botões dela mais o marcador das
         * batidas, que o dono pediu de volta. A qualidade começa escondida; ela mora nos
         * Ajustes e volta em Ajustes › Personalizar o app.
         * 31/12/2026 (pedido do dono, botões mais afastados): o painel de vista saiu da barra e
         * fica no canto de cima da prévia ([StageFloatPills]), onde a coluna dele abre.
         */
        val TRANSPORT_AM_HIDDEN = setOf("quality", "viewModes")
        fun transportStart(): ButtonOrder = ButtonOrder(TRANSPORT_DEFAULT, if (amFlowOn) TRANSPORT_AM_HIDDEN else emptySet())

        val DEFAULT get() = AppCustomization()

        /** Lê o que foi gravado ([get] devolve nulo para a chave ausente). */
        fun decode(get: (String) -> String?): AppCustomization {
            if (get(KEY_SCHEMA) == null) return DEFAULT
            return AppCustomization(
                addBar = readOrder(get(KEY_ADD_ORDER), get(KEY_ADD_HIDDEN), ADD_BAR_DEFAULT, emptySet()),
                layerTools = readOrder(get(KEY_TOOLS_ORDER), get(KEY_TOOLS_HIDDEN), LAYER_TOOLS_DEFAULT, emptySet()),
                transport = readOrder(get(KEY_TRANSPORT_ORDER), get(KEY_TRANSPORT_HIDDEN), TRANSPORT_DEFAULT, TRANSPORT_LOCKED),
                buttonSize = ButtonSize.of(get(KEY_SIZE)),
                showLabels = get(KEY_LABELS) != "0",
            )
        }

        private fun splitIds(raw: String?): List<String> =
            raw.orEmpty().split(',').map { it.trim() }.filter { it.isNotEmpty() }

        private fun readOrder(order: String?, hidden: String?, defaults: List<String>, locked: Set<String>): ButtonOrder {
            val merged = mergeOrder(splitIds(order), defaults)
            val gone = splitIds(hidden).filterTo(LinkedHashSet()) { it in defaults && it !in locked }
            // Tudo escondido não deixa a barra vazia: volta a mostrar.
            return ButtonOrder(merged, if (gone.size >= merged.size) emptySet() else gone)
        }

        /**
         * A ordem salva conciliada com a desta versão: ids desconhecidos e repetidos saem;
         * cada id que falta entra logo depois do vizinho que o precede na ordem padrão
         * (ou no começo, se nenhum dos anteriores estiver na lista).
         */
        fun mergeOrder(saved: List<String>, defaults: List<String>): List<String> {
            val known = defaults.toSet()
            val out = saved.filter { it in known }.distinct().toMutableList()
            defaults.forEachIndexed { i, id ->
                if (id in out) return@forEachIndexed
                var at = 0
                for (j in i - 1 downTo 0) {
                    val k = out.indexOf(defaults[j])
                    if (k >= 0) { at = k + 1; break }
                }
                out.add(at, id)
            }
            return out
        }

        /**
         * A barra de reprodução em três grupos: o ▶ no meio, com os ⇤/⇥ encostados nele
         * (como hoje), o que vem antes à esquerda e o resto à direita.
         */
        fun transportGroups(visible: List<String>): Triple<List<String>, List<String>, List<String>> {
            val play = visible.indexOf("play")
            if (play < 0) return Triple(visible, emptyList(), emptyList())
            val hugs = setOf("previous", "next")
            var from = play
            while (from > 0 && visible[from - 1] in hugs) from--
            var to = play
            while (to < visible.lastIndex && visible[to + 1] in hugs) to++
            return Triple(visible.subList(0, from), visible.subList(from, to + 1), visible.subList(to + 1, visible.size))
        }
    }
}

/** O estado do aparelho, observável (as barras recompõem quando muda nos Ajustes). */
internal object AppCustomizationState {
    var value by mutableStateOf(AppCustomization.DEFAULT)
        private set
    private var loaded = false

    private fun prefs(context: Context) =
        context.applicationContext.getSharedPreferences(AppCustomization.PREFS, Context.MODE_PRIVATE)

    fun ensureLoaded(context: Context) {
        if (loaded) return
        loaded = true
        val p = prefs(context)
        value = runCatching { AppCustomization.decode { key -> p.getString(key, null) } }.getOrDefault(AppCustomization.DEFAULT)
    }

    fun update(context: Context, next: AppCustomization) {
        ensureLoaded(context)
        value = next
        prefs(context).edit().apply {
            if (next.isDefault) clear() else next.encode().forEach { (k, v) -> putString(k, v) }
        }.apply()
    }
}

/** A personalização atual (carrega na primeira leitura). */
@Composable
internal fun appCustomization(): AppCustomization {
    val context = LocalContext.current
    remember { AppCustomizationState.ensureLoaded(context) }
    return AppCustomizationState.value
}
