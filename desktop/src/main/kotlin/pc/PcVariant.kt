package com.aurea.pc

/**
 * Qual Aurea PC abriu. Pedido do dono (15/12/2026): "uma versão do PC do Aurea
 * com a UI do iPad + TODOS os comandos de teclado do AE".
 *
 * - Padrão: o Aurea PC de sempre (Edição em arranjo de computador, timeline do After,
 *   Cena 3D do Blender, tela inicial do PC).
 * - iPad (`-Daurea.ui=ipad` ou `AUREA_UI=ipad`): a interface do Aurea no iPad deitado,
 *   sem nenhuma troca de computador (o layout largo do tablet, a timeline, os painéis,
 *   a tela inicial e a Cena 3D do celular), com o teclado do After Effects inteiro
 *   ([PcAeKeymap]). Mesmo app, mesma conta e mesmos projetos; muda só a casca.
 */
object PcVariant {
    val ipad: Boolean = (System.getProperty("aurea.ui") ?: System.getenv("AUREA_UI"))
        ?.trim()?.equals("ipad", ignoreCase = true) == true
}
