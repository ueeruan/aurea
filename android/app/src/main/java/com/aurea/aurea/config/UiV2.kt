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

    private fun prefs(context: Context) =
        context.applicationContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    /** Na abertura do processo, antes da primeira tela. */
    fun carregar(context: Context) {
        if (carregada) return
        carregada = true
        val p = prefs(context)
        voltouSozinha = p.getBoolean(KEY_VOLTOU, false)
        ligada = disponivel && p.getBoolean(KEY_ON, BuildConfig.UI_V2_DEFAULT) && !voltouSozinha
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
        val anteriorComV2 = p.getBoolean(KEY_ULTIMA_COM_V2, false)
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
            .putBoolean(KEY_ULTIMA_COM_V2, ligada)
            .apply()
    }
}
