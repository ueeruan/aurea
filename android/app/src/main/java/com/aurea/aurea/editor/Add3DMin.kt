package com.aurea.aurea.editor

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ColorFilter
import androidx.compose.ui.graphics.ColorMatrix
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.ui.ds.MinItem
import com.aurea.aurea.ui.ds.MinStrip
import com.aurea.aurea.ui.ds.minText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaSkin
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon

// =============================================================================
// ADICIONAR 3D sem caixas (31/12/2026): as formas desenhadas numa fileira e "Criar" embaixo.
// Um toque cria. As ações são as mesmas da grade antiga (AddLayerPanel.kt). Par do iOS: Add3DMin.swift.
// =============================================================================

/** Uma imagem por forma (a ordem do `Shape3DKind`); desenho nosso, pintado com a cor do tema. */
private val Shape3DPictures = intArrayOf(
    R.drawable.shape3d_pic_0, R.drawable.shape3d_pic_1, R.drawable.shape3d_pic_2, R.drawable.shape3d_pic_3, R.drawable.shape3d_pic_4,
    R.drawable.shape3d_pic_5, R.drawable.shape3d_pic_6, R.drawable.shape3d_pic_7, R.drawable.shape3d_pic_8, R.drawable.shape3d_pic_9,
    R.drawable.shape3d_pic_10, R.drawable.shape3d_pic_11, R.drawable.shape3d_pic_12, R.drawable.shape3d_pic_13, R.drawable.shape3d_pic_14,
    R.drawable.shape3d_pic_15, R.drawable.shape3d_pic_16, R.drawable.shape3d_pic_17, R.drawable.shape3d_pic_18, R.drawable.shape3d_pic_19,
    R.drawable.shape3d_pic_20,
)

/** A forma pintada: vermelho da imagem = luz sobre a cor; verde = brilho branco. */
@Composable
internal fun Shape3DPicture(kind: Int, modifier: Modifier = Modifier, color: Color = AureaSkin.brand) {
    val pic = Shape3DPictures.getOrNull(kind)
    if (pic == null) { Canvas(modifier) { drawShape3DIcon(kind) }; return }
    val paint = remember(color) {
        fun row(c: Float) = floatArrayOf(c * 0.84f, 1f, 0f, 0f, c * 0.2f * 255f)
        ColorFilter.colorMatrix(ColorMatrix(row(color.red) + row(color.green) + row(color.blue) + floatArrayOf(0f, 0f, 0f, 1f, 0f)))
    }
    Image(painterResource(pic), null, modifier, colorFilter = paint)
}

/** [shapes] na ordem do catálogo (com o tipo de cada uma); [create] são os seis de "Criar"; [more] o resto. */
@Composable
internal fun Add3DMinGrid(shapes: List<Pair<Int, ObjectCell>>, create: List<ObjectCell>, more: List<ObjectCell>, moreOpen: Boolean, footer: String, warning: String) {
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).testTag("add.objects.grid")) {
        if (!moreOpen) {
            MinStrip(Modifier.testTag("add.model3d.shapes"), gap = 4.dp) {
                shapes.forEach { (kind, cell) ->
                    MinItem(cell.label, false, Modifier.testTag(cell.tag), width = 76.dp, figure = 58.dp, dot = false, onClick = cell.onClick) { Shape3DPicture(kind, Modifier.size(56.dp)) }
                }
            }
            Text(stringResource(R.string.amin_create), Modifier.padding(start = 16.dp, top = 10.dp, bottom = 2.dp).semantics { heading() },
                style = AureaType.of(15f, FontWeight.SemiBold, color = AureaColors.Text))
        }
        (if (moreOpen) more else create).chunked(3).forEach { row ->
            Row(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                row.forEach { cell ->
                    Box(Modifier.weight(1f), contentAlignment = Alignment.TopCenter) {
                        MinItem(cell.label, false, Modifier.testTag(cell.tag), width = 112.dp, figure = 40.dp, dot = false, lines = if (moreOpen) 2 else 1, onClick = cell.onClick) {
                            when {
                                cell.tag == "add.model3d.text" -> Text("Aa", style = AureaType.of(25f, FontWeight.Bold, color = AureaColors.Text))
                                cell.draw != null -> Canvas(Modifier.size(28.dp)) { cell.draw.invoke(this) }
                                cell.glyph != null -> CupertinoIcon(cell.glyph, 27.dp, AureaColors.Text)
                            }
                        }
                        if (cell.locked) com.aurea.aurea.effects.HyperLockBadge(Modifier.align(Alignment.TopEnd).padding(end = 22.dp))
                    }
                }
                repeat(3 - row.size) { Box(Modifier.weight(1f)) }
            }
        }
        Text(footer, Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp), style = minText(false, 11.5f))
        Text(warning, Modifier.padding(start = 16.dp, end = 16.dp, top = 6.dp, bottom = 12.dp), style = minText(false, 11.5f).copy(color = AureaColors.Warning))
    }
}
