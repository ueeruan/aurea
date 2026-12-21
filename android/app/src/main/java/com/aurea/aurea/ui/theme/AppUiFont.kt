package com.aurea.aurea.ui.theme

import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.text.font.FontFamily

// =============================================================================
// 1.2.5 (pedido dos usuários, aprovado pelo dono em 20/12/2026): a fonte da
// INTERFACE escolhida em Ajustes › Personalizar o app. Nula = a de sempre.
//
// `AureaType.Base` lê [family] e todos os estilos guardados (`by styled`) se
// refazem quando [version] muda. As duas leituras são estado do Compose: quem
// leu um estilo na composição recompõe sozinho quando a fonte troca. Quem
// escolhe e grava é o `AppAppearanceState` (editor/AppAppearance.kt).
// =============================================================================
object AppUiFont {
    private val familyState = mutableStateOf<FontFamily?>(null)
    private val versionState = mutableIntStateOf(0)

    /** A fonte escolhida (nula = a padrão do app). */
    val family: FontFamily? get() = familyState.value

    /** Sobe a cada troca: os estilos guardados se refazem. */
    val version: Int get() = versionState.intValue

    fun apply(next: FontFamily?) {
        if (familyState.value === next) return
        familyState.value = next
        versionState.intValue = versionState.intValue + 1
    }
}
