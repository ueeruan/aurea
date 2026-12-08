package com.aurea.aurea.ui.platform

/**
 * Recursos que só o Aurea PC mostra. O desktop/ compila este código do Android
 * sem mudanças; o celular deixa tudo desligado e a tela fica igual. Pedido do
 * dono (12/11/2026): o trabalho do After Effects é para o PC, sem mudar a UI do
 * Android nem do iOS (exceto o animador de texto novo).
 */
object PlatformFeatures {
    /** Fonte da interface: nula = a do sistema (celular). O PC troca antes da primeira tela. */
    @JvmField @Volatile var uiFontFamily: androidx.compose.ui.text.font.FontFamily? = null

    /** A interface marcada ao criar um projeto: Composição no celular, Edição no PC. */
    @JvmField @Volatile var newProjectUiMode: Int = com.aurea.aurea.state.UI_MODE_COMPOSITION

    /** Teclas que um botão em foco entrega ao app em vez de "clicar" (Aurea PC: Espaço = tocar). Nulo no celular. */
    @JvmField @Volatile var buttonKeys: ((androidx.compose.ui.input.key.KeyEvent) -> Boolean)? = null

    /** A tela inicial da plataforma (Aurea PC: PcHomeScreen); nula = a do celular. Com ela, as telas trocam sem deslizar. */
    @JvmField @Volatile var homeScreen: (@androidx.compose.runtime.Composable (com.aurea.aurea.state.EditorStore) -> Unit)? = null

    /** A mídia do disco entra no projeto pelo caminho dela, sem cópia (Aurea PC, como nos editores de computador). */
    @JvmField @Volatile var linkMedia: Boolean = false

    /** Os arquivos que um modelo 3D usa e estão na pasta dele (.bin, .mtl, texturas). Nulo no celular, que só vê o que a pessoa escolheu. */
    @JvmField @Volatile var modelCompanions: ((java.io.File) -> List<java.io.File>)? = null

    /**
     * O projeto usa um arquivo que sumiu do disco (Aurea PC: a pessoa move ou apaga o original). A exportação
     * que falha por isso para na hora e diz o motivo, em vez de refazer o vídeo em cada degrau. Nulo no celular.
     */
    @JvmField @Volatile var missingMedia: (() -> Boolean)? = null

    /**
     * A loja do celular vende aqui. No Aurea PC é falso (pedido do dono, 07/12/2026): o premium se compra no
     * celular com a conta Aurea, e entrar com a mesma conta no computador libera.
     */
    @JvmField @Volatile var storePurchases: Boolean = true

    /** Controles novos do AE (lotes de 12/11): ligado só pelo Main.kt do PC. */
    @JvmField @Volatile var desktopAe: Boolean = false

    /** Cena 3D no jeito do Blender (12/11): ligado só pelo Main.kt do PC. O celular fica igual. */
    @JvmField @Volatile var desktopScene3d: Boolean = false
}
