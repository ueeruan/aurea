package com.aurea.aurea.config

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.aurea.aurea.BuildConfig

/**
 * UI v2 (teste), desde 10/12/2026: a interface nova da timeline, do inspetor e dos
 * efeitos, medida contra o Alight Motion (docs/rea). Par do iOS: `UiV2` em UiV2.swift.
 *
 * - A escolha fica no APARELHO, nunca no projeto: a v1 abre o mesmo projeto igual.
 * - Só os builds de teste mostram a opção ([BuildConfig.UI_V2_AVAILABLE]); o build da
 *   loja nunca liga a v2. O "AUREA Beta" (buildType beta) já abre com ela ligada.
 * - Duas falhas SEGUIDAS com a v2 ligada desligam a v2 sozinhas ([registrarAbertura]);
 *   a nota da opção conta o que aconteceu.
 */
object UiV2 {
    private const val PREFS = "aurea.ui_v2"
    private const val KEY_ON = "on"
    private const val KEY_FALHAS = "falhas_seguidas"
    private const val KEY_VOLTOU = "voltou_sozinha"
    private const val KEY_ULTIMA_COM_V2 = "ultima_abertura_com_v2"
    internal const val FALHAS_PARA_VOLTAR = 2

    /** O build pode mostrar a opção (debug, alpha, beta, uiTest). */
    val disponivel: Boolean get() = BuildConfig.UI_V2_AVAILABLE

    /** Lido pelos componentes da interface: com `false`, tudo se comporta como a v1. */
    var ligada by mutableStateOf(false)
        private set

    /** A v2 foi desligada sozinha depois de [FALHAS_PARA_VOLTAR] falhas seguidas. */
    var voltouSozinha by mutableStateOf(false)
        private set

    private var carregada = false
    /** A sessão anterior estava com a v2 (lido na abertura, antes de gravar a atual). */
    private var anteriorComV2 = false
    /** A falha da sessão anterior já foi contada na abertura (não conta de novo no CrashReporter). */
    private var contadaNaAbertura = false
    private const val KEY_PENDENTE = "abertura_pendente"

    private fun prefs(context: Context) =
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    /**
     * Na abertura do processo, antes da primeira tela. Uma sessão com a v2 que não
     * chegou a [registrarAbertura] (o app caiu nos primeiros segundos) conta como falha
     * aqui mesmo: o CrashReporter só roda 3 s depois e nunca veria esse crash.
     */
    fun carregar(context: Context) {
        if (carregada) return
        carregada = true
        val p = prefs(context)
        var voltou = p.getBoolean(KEY_VOLTOU, false)
        var on = disponivel && p.getBoolean(KEY_ON, BuildConfig.UI_V2_DEFAULT) && !voltou
        anteriorComV2 = p.getBoolean(KEY_ULTIMA_COM_V2, false)
        var falhas = p.getInt(KEY_FALHAS, 0)
        if (on && anteriorComV2 && p.getBoolean(KEY_PENDENTE, false)) {
            falhas += 1
            contadaNaAbertura = true
            if (falhas >= FALHAS_PARA_VOLTAR) {
                on = false
                voltou = true
                falhas = 0
            }
        }
        voltouSozinha = voltou
        ligada = on
        // commit: o próximo crash pode vir antes de um apply assíncrono chegar ao disco.
        p.edit()
            .putInt(KEY_FALHAS, falhas)
            .putBoolean(KEY_VOLTOU, voltou)
            .putBoolean(KEY_PENDENTE, on)
            .putBoolean(KEY_ULTIMA_COM_V2, on)
            .commit()
    }

    /**
     * A sessão passou dos primeiros segundos: já não conta como queda na abertura.
     * Roda em toda abertura, inclusive quando a tela volta de um processo encerrado
     * pelo sistema (aí [registrarAbertura] não roda e a marca ficaria presa).
     */
    fun marcarEstavel(context: Context) {
        if (!disponivel) return
        prefs(context).edit().putBoolean(KEY_PENDENTE, false).apply()
    }

    /** A opção "Interface nova (teste)". Ligar de novo zera o contador de falhas. */
    fun escolher(context: Context, on: Boolean) {
        if (!disponivel) return
        ligada = on
        voltouSozinha = false
        prefs(context).edit()
            .putBoolean(KEY_ON, on)
            .putBoolean(KEY_VOLTOU, false)
            .putInt(KEY_FALHAS, 0)
            .putBoolean(KEY_ULTIMA_COM_V2, on)
            .apply()
    }

    /**
     * Chamado pelo CrashReporter depois de juntar os relatórios da abertura:
     * [falhasNovas] é quantos crashes novos ele achou da sessão anterior. Conta só as
     * sessões que estavam com a v2 ligada; uma abertura limpa zera a sequência.
     */
    fun registrarAbertura(context: Context, falhasNovas: Int) {
        if (!disponivel) return
        val p = prefs(context)
        // A sessão anterior caiu antes de chegar aqui: já contada em [carregar].
        if (contadaNaAbertura) {
            p.edit().putBoolean(KEY_PENDENTE, false).apply()
            return
        }
        val falhas = when {
            !anteriorComV2 -> 0
            falhasNovas > 0 -> p.getInt(KEY_FALHAS, 0) + 1
            else -> 0
        }
        val voltar = ligada && falhas >= FALHAS_PARA_VOLTAR
        if (voltar) {
            ligada = false
            voltouSozinha = true
        }
        p.edit()
            .putInt(KEY_FALHAS, if (voltar) 0 else falhas)
            .putBoolean(KEY_VOLTOU, voltouSozinha)
            .putBoolean(KEY_PENDENTE, false)
            .putBoolean(KEY_ULTIMA_COM_V2, ligada)
            .apply()
    }
}
