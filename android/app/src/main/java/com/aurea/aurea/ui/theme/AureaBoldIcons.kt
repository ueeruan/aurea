package com.aurea.aurea.ui.theme

// GERADO por tools/icons/build_bold_icons.py. Não edite à mão: mude o script e rode de novo.

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.BlendMode
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Paint
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.unit.Dp

/**
 * UI v2: os ícones encorpados do app (traço grosso, cantos redondos e meio-tom).
 * Mesma geometria do `AureaBoldIcons.swift`. [boldGlyphFor] troca cada glifo da
 * fonte CupertinoIcons pelo desenho novo.
 */
enum class BoldGlyph { Undo, Redo, Previous, Next, JumpStart, JumpEnd, ExitProject, ExportBox, Play, Pause, Bookmark, BookmarkFill, Copy, Sidebar, Close, Speed, Speaker, SpeakerMute, TrimStart, Split, TrimEnd, MoveStart, ExtendStart, MoveEnd, ExtendEnd, ColorFill, BorderShadow, BlendOpacity, Mask, MoveTransform, MotionSculpt, EditText, EditPoints, EditDrawing, EditShape, Group, Camera, Light, Particles, Material, Presets, Effects, CutTransition, Ungroup, ChevronDown, ChevronUp, ChevronLeft, ChevronRight, ChevronLeft2, ArrowUp, ArrowDown, ArrowLeftRight, ArrowUpArrowDown, Swap, ArrowLeftToLine, ArrowRightToLine, ArrowUpToLine, ArrowDownToLine, ArrowTurnLeftDown, ArrowTurnUpRight, Reset, Loop, SquareArrowDownRight, SquareArrowLeftRight, SquareArrowUpDown, SquareArrowLeft, SquareArrowRight, Share, DocExport, Download, CloudDownload, TriangleDown, TriangleRight, Fullscreen, FullscreenExit, RectExpand, Exit, PlayCircle, PauseCircle, PlayRectangle, Circle, CircleFill, Square, SquareFill, Rhombus, RhombusFill, Diamond, DiamondFill, SoloOff, SoloOn, Star, StarFill, Heart, HeartFill, Check, CheckCircle, CheckCircleFill, CheckSeal, CheckSquare, CheckSquareFill, XCircle, XCircleFill, Plus, PlusCircle, PlusSquare, PlusOnSquare, Minus, MinusCircle, DeleteLeft, NoSign, Info, InfoFill, Question, Warning, Bubble, BubbleWarning, Captions, Viewfinder, CameraViewfinder, Videocam, Film, Photo, PhotoStack, Tv, MusicNote, MusicNotes, Mic, Waveform, Pulse, Metronome, Crop, Scissors, Paintbrush, Eyedropper, ColorFilter, Drop, DropFill, TextFormat, Squiggle, Hand, Bolt, Snow, Wrench, Sliders, SliderBelowRect, Timer, Clock, Tortoise, Hare, RectStack, Grid3x2, Split2x2, Grid, PixelGrid, DotGrid, DotHex, Table, Dock, Lines3, Ellipsis, EllipsisVertical, Search, ZoomIn, ZoomOut, Book, Clipboard, DocText, Folder, FolderPlus, Trash, Gear, House, Flag, Link, LinkCircle, Lock, LockOpen, Person, People, Phone, Chart, Eye, EyeSlash, MotionBlur, SidebarRight, FrameShape, Flower }

@Composable
fun BoldIcon(glyph: BoldGlyph, size: Dp, tint: Color, modifier: Modifier = Modifier, ball: Color = LocalBoldBall.current ?: boldBallColor(tint)) {
    Canvas(modifier.size(size)) {
        val side = this.size.minDimension
        drawBoldIcon(glyph, side, tint, Offset((this.size.width - side) / 2f, (this.size.height - side) / 2f), ball)
    }
}

/** A cor da bolinha num trecho da tela (branca em cima do tubo azul). */
val LocalBoldBall = androidx.compose.runtime.staticCompositionLocalOf<Color?> { null }

/** A bolinha da logo: na cor de destaque do tema quando o ícone é claro; senão, na cor do ícone. */
fun boldBallColor(tint: Color): Color =
    if (tint.alpha >= 0.85f && tint.luminance() > 0.7f) AureaColors.Accent else tint

/** Desenha o ícone numa caixa `sizePx`×`sizePx` com o canto em [topLeft] (a timeline usa direto). */
fun DrawScope.drawBoldIcon(glyph: BoldGlyph, sizePx: Float, tint: Color, topLeft: Offset = Offset.Zero, ball: Color = tint) {
    val parts = BoldIconData.parts(glyph)
    val k = sizePx / 24f
    val layer = glyph in BoldIconData.Hollow
    if (layer) drawContext.canvas.saveLayer(Rect(topLeft, Size(sizePx, sizePx)), Paint())
    translate(topLeft.x, topLeft.y) {
        scale(k, k, pivot = Offset.Zero) {
            for (p in parts) when (p.style) {
                BoldIconData.LINE -> drawPath(p.path, tint, style = BoldIconData.Line)
                BoldIconData.DASH -> drawPath(p.path, tint, style = BoldIconData.Dash)
                BoldIconData.SOLID -> { drawPath(p.path, tint); drawPath(p.path, tint, style = BoldIconData.Soft) }
                BoldIconData.DOT -> drawPath(p.path, tint, style = BoldIconData.Dot)
                BoldIconData.CUT -> drawPath(p.path, Color.Black, style = BoldIconData.Line, blendMode = BlendMode.Clear)
                BoldIconData.BALL -> drawPath(p.path, if (ball == tint) SolidColor(tint) else BoldIconData.ballBrush(p.path.getBounds(), ball))
                BoldIconData.HOLE -> drawPath(p.path, Color.Black, blendMode = BlendMode.Clear)
                else -> drawPath(p.path, tint.copy(alpha = tint.alpha * BoldIconData.TONE_ALPHA))
            }
        }
    }
    if (layer) drawContext.canvas.restore()
}

/** O ícone novo de um glifo da fonte CupertinoIcons (os codepoints de CupertinoGlyph e ShellGlyph). */
fun boldGlyphFor(c: Char): BoldGlyph? = when (c.code) {
    0xE000 -> BoldGlyph.MotionBlur // MotionBlur
    0xF21C -> BoldGlyph.Reset // ArrowCounterclockwise
    0xF35D -> BoldGlyph.ArrowDown // ArrowDown
    0xF366 -> BoldGlyph.ArrowUp // ArrowUp
    0xF36E -> BoldGlyph.XCircleFill // XmarkCircleFill
    0xF37D -> BoldGlyph.FullscreenExit // FullscreenExit
    0xF37E -> BoldGlyph.EditDrawing // Pencil
    0xF386 -> BoldGlyph.Fullscreen // Fullscreen
    0xF3C9 -> BoldGlyph.RectStack // RectangleStack
    0xF3CF -> BoldGlyph.ChevronLeft // ChevronBack
    0xF3D2 -> BoldGlyph.ChevronLeft // ChevronLeft
    0xF3D3 -> BoldGlyph.ChevronRight // ChevronRight
    0xF3E7 -> BoldGlyph.Book // Book
    0xF3E9 -> BoldGlyph.Bookmark // Bookmark
    0xF3EA -> BoldGlyph.BookmarkFill // BookmarkSolid
    0xF3F5 -> BoldGlyph.Camera // Camera
    0xF3F6 -> BoldGlyph.Camera // CameraFill
    0xF3FE -> BoldGlyph.CheckCircle // CheckmarkCircle
    0xF3FF -> BoldGlyph.CheckCircleFill // CheckmarkCircleFill
    0xF400 -> BoldGlyph.CircleFill // CircleFill
    0xF401 -> BoldGlyph.Circle // Circle
    0xF404 -> BoldGlyph.Close // Xmark
    0xF405 -> BoldGlyph.XCircle // XmarkCircle
    0xF419 -> BoldGlyph.Person // PersonCropCircle
    0xF424 -> BoldGlyph.Eye // Eye
    0xF425 -> BoldGlyph.Eye // EyeFill
    0xF42C -> BoldGlyph.Flag // Flag
    0xF434 -> BoldGlyph.Folder // Folder
    0xF435 -> BoldGlyph.Folder // FolderFill
    0xF43C -> BoldGlyph.Gear // Gear
    0xF43D -> BoldGlyph.Gear // GearAltFill
    0xF442 -> BoldGlyph.Heart // Heart
    0xF443 -> BoldGlyph.HeartFill // HeartFill
    0xF447 -> BoldGlyph.House // House
    0xF44C -> BoldGlyph.Info // InfoCircle
    0xF460 -> BoldGlyph.Mic // Mic
    0xF461 -> BoldGlyph.Mic // MicFill
    0xF463 -> BoldGlyph.MinusCircle // MinusCircle
    0xF46A -> BoldGlyph.Ellipsis // Ellipsis
    0xF46B -> BoldGlyph.MusicNote // MusicNote
    0xF46C -> BoldGlyph.MusicNotes // MusicNote2
    0xF478 -> BoldGlyph.Pause // PauseFill
    0xF47B -> BoldGlyph.People // Person3
    0xF47C -> BoldGlyph.People // Person3Fill
    0xF487 -> BoldGlyph.Play // Play
    0xF488 -> BoldGlyph.Play // PlayFill
    0xF489 -> BoldGlyph.Plus // Plus
    0xF48A -> BoldGlyph.PlusCircle // AddCircled
    0xF4A5 -> BoldGlyph.Search // Search
    0xF4BE -> BoldGlyph.Clock // Clock
    0xF4C4 -> BoldGlyph.Trash // Trash
    0xF4C8 -> BoldGlyph.Lock // Lock
    0xF4C9 -> BoldGlyph.Lock // LockFill
    0xF4CA -> BoldGlyph.Share // SquareArrowUp
    0xF4CC -> BoldGlyph.Videocam // Videocam
    0xF4CD -> BoldGlyph.Videocam // VideocamFill
    0xF4E6 -> BoldGlyph.Loop // Arrow2Squarepath
    0xF4EB -> BoldGlyph.Download // ArrowDownCircle
    0xF4EC -> BoldGlyph.Download // ArrowDownCircleFill
    0xF4F7 -> BoldGlyph.SquareArrowDownRight // ArrowDownRightSquare
    0xF4FB -> BoldGlyph.ArrowDownToLine // ArrowDownToLine
    0xF500 -> BoldGlyph.ArrowLeftRight // ArrowLeftRight
    0xF503 -> BoldGlyph.SquareArrowLeftRight // ArrowLeftRightSquare
    0xF505 -> BoldGlyph.SquareArrowLeft // ArrowLeftSquare
    0xF507 -> BoldGlyph.ArrowLeftToLine // ArrowLeftToLine
    0xF50B -> BoldGlyph.Swap // ArrowRightArrowLeft
    0xF512 -> BoldGlyph.SquareArrowRight // ArrowRightSquare
    0xF514 -> BoldGlyph.ArrowRightToLine // ArrowRightToLine
    0xF519 -> BoldGlyph.ArrowTurnLeftDown // ArrowTurnLeftDown
    0xF51E -> BoldGlyph.ArrowTurnUpRight // ArrowTurnUpRight
    0xF51F -> BoldGlyph.ArrowUpArrowDown // ArrowUpArrowDown
    0xF528 -> BoldGlyph.DocExport // ArrowUpDoc
    0xF52D -> BoldGlyph.SquareArrowUpDown // ArrowUpDownSquare
    0xF53D -> BoldGlyph.ArrowUpToLine // ArrowUpToLine
    0xF544 -> BoldGlyph.Undo // ArrowUturnLeft
    0xF549 -> BoldGlyph.Redo // ArrowUturnRight
    0xF55D -> BoldGlyph.TriangleDown // ArrowtriangleDownFill
    0xF569 -> BoldGlyph.TriangleRight // ArrowtriangleRightFill
    0xF578 -> BoldGlyph.Previous // BackwardEnd
    0xF579 -> BoldGlyph.Previous // BackwardEndAlt
    0xF593 -> BoldGlyph.Bolt // Bolt
    0xF5A3 -> BoldGlyph.Bubble // BubbleLeft
    0xF5B9 -> BoldGlyph.CameraViewfinder // CameraViewfinder
    0xF5BE -> BoldGlyph.Captions // CaptionsBubble
    0xF5BF -> BoldGlyph.Captions // CaptionsBubbleFill
    0xF5CB -> BoldGlyph.CheckSeal // CheckmarkSeal
    0xF5CF -> BoldGlyph.CheckSquare // CheckmarkSquare
    0xF5D0 -> BoldGlyph.CheckSquareFill // CheckmarkSquareFill
    0xF5D5 -> BoldGlyph.ChevronDown // ChevronDown
    0xF5DA -> BoldGlyph.ChevronLeft2 // ChevronLeft2
    0xF5E5 -> BoldGlyph.ChevronUp // ChevronUp
    0xF5EC -> BoldGlyph.DotGrid // CircleGrid3x3
    0xF5EE -> BoldGlyph.DotHex // CircleGridHex
    0xF5F0 -> BoldGlyph.BlendOpacity // CircleLefthalfFill
    0xF618 -> BoldGlyph.Crop // Crop
    0xF61A -> BoldGlyph.Material // Cube
    0xF61B -> BoldGlyph.Material // CubeBox
    0xF61C -> BoldGlyph.Material // CubeBoxFill
    0xF61D -> BoldGlyph.Material // CubeFill
    0xF621 -> BoldGlyph.DeleteLeft // DeleteLeft
    0xF632 -> BoldGlyph.Clipboard // DocOnClipboard
    0xF634 -> BoldGlyph.Copy // DocOnDoc
    0xF638 -> BoldGlyph.DocText // DocText
    0xF656 -> BoldGlyph.BubbleWarning // ExclamationmarkBubble
    0xF660 -> BoldGlyph.Warning // ExclamationmarkTriangle
    0xF662 -> BoldGlyph.EyeSlash // EyeSlash
    0xF664 -> BoldGlyph.Eyedropper // Eyedropper
    0xF66B -> BoldGlyph.Film // Film
    0xF678 -> BoldGlyph.FolderPlus // FolderBadgePlus
    0xF67F -> BoldGlyph.Next // ForwardEnd
    0xF680 -> BoldGlyph.Next // ForwardEndAlt
    0xF6A5 -> BoldGlyph.Grid // Grid
    0xF6B1 -> BoldGlyph.Hand // HandRaised
    0xF6B9 -> BoldGlyph.Hare // Hare
    0xF6CA -> BoldGlyph.House // HouseFill
    0xF6CF -> BoldGlyph.InfoFill // InfoCircleFill
    0xF6DD -> BoldGlyph.Light // Lightbulb
    0xF6E1 -> BoldGlyph.Lines3 // LineHorizontal3
    0xF6E5 -> BoldGlyph.Link // Link
    0xF6E6 -> BoldGlyph.LinkCircle // LinkCircle
    0xF6E7 -> BoldGlyph.LinkCircle // LinkCircleFill
    0xF6FA -> BoldGlyph.LockOpen // LockOpen
    0xF6FB -> BoldGlyph.LockOpen // LockOpenFill
    0xF70B -> BoldGlyph.Metronome // Metronome
    0xF70F -> BoldGlyph.Minus // Minus
    0xF727 -> BoldGlyph.NoSign // Nosign
    0xF72E -> BoldGlyph.Paintbrush // Paintbrush
    0xF72F -> BoldGlyph.Paintbrush // PaintbrushFill
    0xF736 -> BoldGlyph.PauseCircle // PauseCircle
    0xF73D -> BoldGlyph.EditDrawing // PencilOutline
    0xF767 -> BoldGlyph.Photo // Photo
    0xF768 -> BoldGlyph.Photo // PhotoFill
    0xF76A -> BoldGlyph.PhotoStack // PhotoOnRectangle
    0xF76F -> BoldGlyph.PlayCircle // PlayCircle
    0xF771 -> BoldGlyph.PlayRectangle // PlayRectangle
    0xF77E -> BoldGlyph.PlusSquare // PlusSquare
    0xF781 -> BoldGlyph.PlusOnSquare // PlusSquareOnSquare
    0xF78F -> BoldGlyph.Question // QuestionCircle
    0xF79E -> BoldGlyph.RectExpand // RectangleArrowUpRightArrowDownLeft
    0xF7A3 -> BoldGlyph.Dock // RectangleDock
    0xF7BF -> BoldGlyph.Loop // Repeat
    0xF7C2 -> BoldGlyph.Rhombus // Rhombus
    0xF7C3 -> BoldGlyph.RhombusFill // RhombusFill
    0xF7C9 -> BoldGlyph.Scissors // Scissors
    0xF7CB -> BoldGlyph.Squiggle // Scribble
    0xF7D7 -> BoldGlyph.SidebarRight // SidebarRight
    0xF7DC -> BoldGlyph.Sliders // SliderHorizontal3
    0xF7DD -> BoldGlyph.SliderBelowRect // SliderHorizontalBelowRectangle
    0xF7DF -> BoldGlyph.SoloOff // SmallcircleCircle
    0xF7E0 -> BoldGlyph.SoloOn // SoloOn
    0xF7E7 -> BoldGlyph.Snow // Snow
    0xF7E8 -> BoldGlyph.Effects // Sparkles
    0xF7EB -> BoldGlyph.Speaker // Speaker2
    0xF7EE -> BoldGlyph.SpeakerMute // SpeakerSlash
    0xF7F5 -> BoldGlyph.Speed // Speedometer
    0xF7F8 -> BoldGlyph.Square // Square
    0xF7FF -> BoldGlyph.SquareFill // SquareFill
    0xF804 -> BoldGlyph.Ungroup // SquareGrid2x2
    0xF806 -> BoldGlyph.Grid3x2 // SquareGrid3x2
    0xF808 -> BoldGlyph.PixelGrid // PixelGrid
    0xF80C -> BoldGlyph.EditShape // SquareOnCircle
    0xF80D -> BoldGlyph.Copy // SquareOnSquare
    0xF813 -> BoldGlyph.Split2x2 // SquareSplit2x2
    0xF816 -> BoldGlyph.Group // SquareStack3dDownDottedline
    0xF817 -> BoldGlyph.Group // SquareStack3dDownRight
    0xF818 -> BoldGlyph.Group // SquareStack3dDownRightFill
    0xF819 -> BoldGlyph.Group // SquareStack3dUp
    0xF81F -> BoldGlyph.Star // Star
    0xF822 -> BoldGlyph.StarFill // StarFill
    0xF831 -> BoldGlyph.Diamond // SuitDiamond
    0xF832 -> BoldGlyph.DiamondFill // SuitDiamondFill
    0xF844 -> BoldGlyph.Table // Table
    0xF85C -> BoldGlyph.TextFormat // Textformat
    0xF860 -> BoldGlyph.TextFormat // TextformatAlt
    0xF868 -> BoldGlyph.Timer // Timer
    0xF86A -> BoldGlyph.Tortoise // Tortoise
    0xF881 -> BoldGlyph.Tv // Tv
    0xF88D -> BoldGlyph.Viewfinder // Viewfinder
    0xF891 -> BoldGlyph.Presets // WandRaysInverse
    0xF892 -> BoldGlyph.Presets // WandStars
    0xF894 -> BoldGlyph.Waveform // Waveform
    0xF89A -> BoldGlyph.Pulse // WaveformPathEcg
    0xF8A0 -> BoldGlyph.Wrench // Wrench
    0xF8AC -> BoldGlyph.ZoomIn // ZoomIn
    0xF8AD -> BoldGlyph.ZoomOut // ZoomOut
    0xF8B7 -> BoldGlyph.Chart // ChartBarAltFill
    0xF8C1 -> BoldGlyph.Check // CheckmarkAlt
    0xF8C4 -> BoldGlyph.CloudDownload // CloudDownload
    0xF8C8 -> BoldGlyph.ColorFilter // ColorFilter
    0xF8CF -> BoldGlyph.Phone // DevicePhonePortrait
    0xF8D8 -> BoldGlyph.Drop // Drop
    0xF8D9 -> BoldGlyph.Drop // DropFill
    0xF8DA -> BoldGlyph.EllipsisVertical // EllipsisVertical
    0xF8F8 -> BoldGlyph.MoveTransform // Move
    0xF905 -> BoldGlyph.Scissors // ScissorsAlt
    0xF90C -> BoldGlyph.Exit // ExitBox
    else -> null
}

internal class BoldPart(val style: Int, val path: Path)

internal object BoldIconData {
    const val LINE = 0
    const val DASH = 1
    const val SOLID = 2
    const val DOT = 4
    const val CUT = 5
    const val HOLE = 6
    const val BALL = 7
    /** Luz no alto à direita e sombra embaixo, como a bolinha da logo. */
    fun ballBrush(b: Rect, c: Color): Brush = Brush.radialGradient(
        0f to lerp(c, Color.White, 0.6f), 0.45f to c, 1f to lerp(c, Color.Black, 0.28f),
        center = Offset(b.left + b.width * 0.64f, b.top + b.height * 0.3f), radius = b.width * 0.8f,
    )
    const val TONE_ALPHA = 0.34f
    val Line = Stroke(2.2f, cap = StrokeCap.Round, join = StrokeJoin.Round)
    val Dash = Stroke(2.2f, cap = StrokeCap.Round, join = StrokeJoin.Round, pathEffect = PathEffect.dashPathEffect(floatArrayOf(2.3f, 2.5f)))
    val Soft = Stroke(1.2f, join = StrokeJoin.Round)
    val Dot = Stroke(2.2f, cap = StrokeCap.Round, join = StrokeJoin.Round, pathEffect = PathEffect.dashPathEffect(floatArrayOf(0.01f, 3.5f)))
    /** Os que têm parte vazada (precisam de uma camada própria). */
    val Hollow: Set<BoldGlyph> = setOf(BoldGlyph.BookmarkFill, BoldGlyph.CheckCircleFill, BoldGlyph.CheckSquareFill, BoldGlyph.XCircleFill, BoldGlyph.InfoFill, BoldGlyph.EyeSlash)

    private val cache = HashMap<BoldGlyph, List<BoldPart>>()

    fun parts(g: BoldGlyph): List<BoldPart> = cache.getOrPut(g) {
        raw(g).map { (style, ops) -> BoldPart(style, decode(ops)) }
    }

    /** 0 = M x y · 1 = L x y · 2 = C x1 y1 x2 y2 x y · 3 = Z */
    private fun decode(o: FloatArray): Path = Path().apply {
        var i = 0
        while (i < o.size) {
            when (o[i].toInt()) {
                0 -> { moveTo(o[i + 1], o[i + 2]); i += 3 }
                1 -> { lineTo(o[i + 1], o[i + 2]); i += 3 }
                2 -> { cubicTo(o[i + 1], o[i + 2], o[i + 3], o[i + 4], o[i + 5], o[i + 6]); i += 7 }
                else -> { close(); i += 1 }
            }
        }
    }

    private fun raw(g: BoldGlyph): List<Pair<Int, FloatArray>> =
        Packed[g.ordinal].split(';').map { part ->
            val colon = part.indexOf(':')
            part.substring(0, colon).toInt() to part.substring(colon + 1).split(',').map { it.toFloat() }.toFloatArray()
        }

    /** Um texto por ícone, na ordem do [BoldGlyph]: partes 'estilo:números' separadas por ';'. */
    private val Packed = arrayOf(
        "0:0,9,9.5,1,15,9.5,2,17.623,9.5,19.75,11.627,19.75,14.25,2,19.75,16.873,17.623,19,15,19,1,11,19;2:0,9,5.5,1,9,13.5,1,4,9.5,3", // Undo
        "0:0,15,9.5,1,9,9.5,2,6.377,9.5,4.25,11.627,4.25,14.25,2,4.25,16.873,6.377,19,9,19,1,13,19;2:0,15,5.5,1,15,13.5,1,20,9.5,3", // Redo
        "2:0,5.2,4.6,1,5.6,4.6,2,6.373,4.6,7,5.227,7,6,1,7,18,2,7,18.773,6.373,19.4,5.6,19.4,1,5.2,19.4,2,4.427,19.4,3.8,18.773,3.8,18,1,3.8,6,2,3.8,5.227,4.427,4.6,5.2,4.6,3;2:0,19.6,5.4,1,9.6,12,1,19.6,18.6,3", // Previous
        "2:0,18.8,4.6,1,18.4,4.6,2,17.627,4.6,17,5.227,17,6,1,17,18,2,17,18.773,17.627,19.4,18.4,19.4,1,18.8,19.4,2,19.573,19.4,20.2,18.773,20.2,18,1,20.2,6,2,20.2,5.227,19.573,4.6,18.8,4.6,3;2:0,4.4,5.4,1,14.4,12,1,4.4,18.6,3", // Next
        "7:0,8.3,12,2,8.3,13.823,6.823,15.3,5,15.3,2,3.177,15.3,1.7,13.823,1.7,12,2,1.7,10.177,3.177,8.7,5,8.7,2,6.823,8.7,8.3,10.177,8.3,12,3;2:0,19,6.5,1,19,17.5,1,11,12,3", // JumpStart
        "7:0,15.7,12,2,15.7,13.823,17.177,15.3,19,15.3,2,20.823,15.3,22.3,13.823,22.3,12,2,22.3,10.177,20.823,8.7,19,8.7,2,17.177,8.7,15.7,10.177,15.7,12,3;2:0,5,6.5,1,5,17.5,1,13,12,3", // JumpEnd
        "0:0,10,4.5,1,7.5,4.5,2,5.843,4.5,4.5,5.843,4.5,7.5,1,4.5,16.5,2,4.5,18.157,5.843,19.5,7.5,19.5,1,10,19.5,0,20,12,1,10,12,0,13.5,8,1,9.5,12,1,13.5,16", // ExitProject
        "0:0,19.5,13.5,1,19.5,16.5,2,19.5,18.157,18.157,19.5,16.5,19.5,1,7.5,19.5,2,5.843,19.5,4.5,18.157,4.5,16.5,1,4.5,7.5,2,4.5,5.843,5.843,4.5,7.5,4.5,1,10.5,4.5,0,14.5,4.5,1,19.5,4.5,1,19.5,9.5,0,19,5,1,11.5,12.5", // ExportBox
        "2:0,7.2,4.8,1,19.6,12,1,7.2,19.2,3", // Play
        "2:0,7.5,4.6,1,8.5,4.6,2,9.439,4.6,10.2,5.361,10.2,6.3,1,10.2,17.7,2,10.2,18.639,9.439,19.4,8.5,19.4,1,7.5,19.4,2,6.561,19.4,5.8,18.639,5.8,17.7,1,5.8,6.3,2,5.8,5.361,6.561,4.6,7.5,4.6,3;2:0,15.5,4.6,1,16.5,4.6,2,17.439,4.6,18.2,5.361,18.2,6.3,1,18.2,17.7,2,18.2,18.639,17.439,19.4,16.5,19.4,1,15.5,19.4,2,14.561,19.4,13.8,18.639,13.8,17.7,1,13.8,6.3,2,13.8,5.361,14.561,4.6,15.5,4.6,3", // Pause
        "0:0,12,21,1,6.6,14.8,2,4.047,11.905,4.231,7.513,7.016,4.841,2,9.802,2.17,14.198,2.17,16.984,4.841,2,19.769,7.513,19.953,11.905,17.4,14.8,3;7:0,14.9,10,2,14.9,11.602,13.602,12.9,12,12.9,2,10.398,12.9,9.1,11.602,9.1,10,2,9.1,8.398,10.398,7.1,12,7.1,2,13.602,7.1,14.9,8.398,14.9,10,3", // Bookmark
        "2:0,12,21,1,6.6,14.8,2,4.047,11.905,4.231,7.513,7.016,4.841,2,9.802,2.17,14.198,2.17,16.984,4.841,2,19.769,7.513,19.953,11.905,17.4,14.8,3;6:0,14.9,10,2,14.9,11.602,13.602,12.9,12,12.9,2,10.398,12.9,9.1,11.602,9.1,10,2,9.1,8.398,10.398,7.1,12,7.1,2,13.602,7.1,14.9,8.398,14.9,10,3", // BookmarkFill
        "0:0,16,5.5,2,15.575,4.516,14.569,3.912,13.5,4,1,6.5,4,2,5.119,4,4,5.119,4,6.5,1,4,13.5,2,3.912,14.569,4.516,15.575,5.5,16;2:0,11,9,1,18,9,2,19.105,9,20,9.895,20,11,1,20,18,2,20,19.105,19.105,20,18,20,1,11,20,2,9.895,20,9,19.105,9,18,1,9,11,2,9,9.895,9.895,9,11,9,3", // Copy
        "0:0,4,6.5,1,13,6.5,0,9,12,1,20,12,0,4,17.5,1,10,17.5;7:0,21.236,6.5,2,21.236,8.011,20.011,9.236,18.5,9.236,2,16.989,9.236,15.764,8.011,15.764,6.5,2,15.764,4.989,16.989,3.764,18.5,3.764,2,20.011,3.764,21.236,4.989,21.236,6.5,3;7:0,18.236,17.5,2,18.236,19.011,17.011,20.236,15.5,20.236,2,13.989,20.236,12.764,19.011,12.764,17.5,2,12.764,15.989,13.989,14.764,15.5,14.764,2,17.011,14.764,18.236,15.989,18.236,17.5,3", // Sidebar
        "0:0,6.2,6.2,1,17.8,17.8;0:0,17.8,6.2,1,6.2,17.8", // Close
        "0:0,5.4,17.6,2,2.483,14.108,2.791,8.947,6.103,5.827,2,9.415,2.706,14.585,2.706,17.897,5.827,2,21.209,8.947,21.517,14.108,18.6,17.6,0,12.6,12.8,1,16,8.8;7:0,14.508,13.6,2,14.508,14.985,13.385,16.108,12,16.108,2,10.615,16.108,9.492,14.985,9.492,13.6,2,9.492,12.215,10.615,11.092,12,11.092,2,13.385,11.092,14.508,12.215,14.508,13.6,3", // Speed
        "2:0,3.8,9.4,2,3.8,8.6,4.4,8,5.2,8,1,7.9,8,1,12.1,4.5,2,12.8,3.9,13.8,4.4,13.8,5.3,1,13.8,18.7,2,13.8,19.6,12.8,20.1,12.1,19.5,1,7.9,16,1,5.2,16,2,4.4,16,3.8,15.4,3.8,14.6,3;0:0,16.209,9.325,2,16.967,10.007,17.4,10.98,17.4,12,2,17.4,13.02,16.967,13.993,16.209,14.675;0:0,18.428,6.484,2,20.058,7.853,21,9.872,21,12,2,21,14.128,20.058,16.147,18.428,17.516", // Speaker
        "2:0,3.8,9.4,2,3.8,8.6,4.4,8,5.2,8,1,7.9,8,1,12.1,4.5,2,12.8,3.9,13.8,4.4,13.8,5.3,1,13.8,18.7,2,13.8,19.6,12.8,20.1,12.1,19.5,1,7.9,16,1,5.2,16,2,4.4,16,3.8,15.4,3.8,14.6,3;0:0,16.6,9.4,1,21.2,14.6;0:0,21.2,9.4,1,16.6,14.6", // SpeakerMute
        "1:0,5,8,1,6.4,8,2,7.836,8,9,9.164,9,10.6,1,9,14.6,2,9,16.036,7.836,17.2,6.4,17.2,1,5,17.2,2,3.564,17.2,2.4,16.036,2.4,14.6,1,2.4,10.6,2,2.4,9.164,3.564,8,5,8,3;2:0,17.4,8.2,1,19.2,8.2,2,20.525,8.2,21.6,9.275,21.6,10.6,1,21.6,14.6,2,21.6,15.925,20.525,17,19.2,17,1,17.4,17,2,16.075,17,15,15.925,15,14.6,1,15,10.6,2,15,9.275,16.075,8.2,17.4,8.2,3;0:0,12,6,1,12,21;7:0,14.7,4,2,14.7,5.491,13.491,6.7,12,6.7,2,10.509,6.7,9.3,5.491,9.3,4,2,9.3,2.509,10.509,1.3,12,1.3,2,13.491,1.3,14.7,2.509,14.7,4,3", // TrimStart
        "2:0,4.8,8.2,1,6.6,8.2,2,7.925,8.2,9,9.275,9,10.6,1,9,14.6,2,9,15.925,7.925,17,6.6,17,1,4.8,17,2,3.475,17,2.4,15.925,2.4,14.6,1,2.4,10.6,2,2.4,9.275,3.475,8.2,4.8,8.2,3;2:0,17.4,8.2,1,19.2,8.2,2,20.525,8.2,21.6,9.275,21.6,10.6,1,21.6,14.6,2,21.6,15.925,20.525,17,19.2,17,1,17.4,17,2,16.075,17,15,15.925,15,14.6,1,15,10.6,2,15,9.275,16.075,8.2,17.4,8.2,3;0:0,12,6,1,12,21;7:0,14.7,4,2,14.7,5.491,13.491,6.7,12,6.7,2,10.509,6.7,9.3,5.491,9.3,4,2,9.3,2.509,10.509,1.3,12,1.3,2,13.491,1.3,14.7,2.509,14.7,4,3", // Split
        "1:0,19,8,1,17.6,8,2,16.164,8,15,9.164,15,10.6,1,15,14.6,2,15,16.036,16.164,17.2,17.6,17.2,1,19,17.2,2,20.436,17.2,21.6,16.036,21.6,14.6,1,21.6,10.6,2,21.6,9.164,20.436,8,19,8,3;2:0,6.6,8.2,1,4.8,8.2,2,3.475,8.2,2.4,9.275,2.4,10.6,1,2.4,14.6,2,2.4,15.925,3.475,17,4.8,17,1,6.6,17,2,7.925,17,9,15.925,9,14.6,1,9,10.6,2,9,9.275,7.925,8.2,6.6,8.2,3;0:0,12,6,1,12,21;7:0,9.3,4,2,9.3,5.491,10.509,6.7,12,6.7,2,13.491,6.7,14.7,5.491,14.7,4,2,14.7,2.509,13.491,1.3,12,1.3,2,10.509,1.3,9.3,2.509,9.3,4,3", // TrimEnd
        "0:0,3.4,4.6,1,3.4,21;2:0,1,2.6,1,5.8,2.6,1,3.4,5.4,3;2:0,14.6,7.6,1,19.6,7.6,2,20.705,7.6,21.6,8.495,21.6,9.6,1,21.6,14.4,2,21.6,15.505,20.705,16.4,19.6,16.4,1,14.6,16.4,2,13.495,16.4,12.6,15.505,12.6,14.4,1,12.6,9.6,2,12.6,8.495,13.495,7.6,14.6,7.6,3;0:0,10.4,12,1,6.4,12;0:0,8.7,9.6,1,6.3,12,1,8.7,14.4", // MoveStart
        "0:0,3.4,4.6,1,3.4,21;2:0,1,2.6,1,5.8,2.6,1,3.4,5.4,3;2:0,14.6,7.6,1,19.6,7.6,2,20.705,7.6,21.6,8.495,21.6,9.6,1,21.6,14.4,2,21.6,15.505,20.705,16.4,19.6,16.4,1,14.6,16.4,2,13.495,16.4,12.6,15.505,12.6,14.4,1,12.6,9.6,2,12.6,8.495,13.495,7.6,14.6,7.6,3;1:0,12.6,7.5,1,8,7.5,2,6.9,7.5,6,8.4,6,9.5,1,6,14.5,2,6,15.6,6.9,16.5,8,16.5,1,12.6,16.5", // ExtendStart
        "0:0,20.6,4.6,1,20.6,21;2:0,23,2.6,1,18.2,2.6,1,20.6,5.4,3;2:0,9.4,7.6,1,4.4,7.6,2,3.295,7.6,2.4,8.495,2.4,9.6,1,2.4,14.4,2,2.4,15.505,3.295,16.4,4.4,16.4,1,9.4,16.4,2,10.505,16.4,11.4,15.505,11.4,14.4,1,11.4,9.6,2,11.4,8.495,10.505,7.6,9.4,7.6,3;0:0,13.6,12,1,17.6,12;0:0,15.3,9.6,1,17.7,12,1,15.3,14.4", // MoveEnd
        "0:0,20.6,4.6,1,20.6,21;2:0,23,2.6,1,18.2,2.6,1,20.6,5.4,3;2:0,9.4,7.6,1,4.4,7.6,2,3.295,7.6,2.4,8.495,2.4,9.6,1,2.4,14.4,2,2.4,15.505,3.295,16.4,4.4,16.4,1,9.4,16.4,2,10.505,16.4,11.4,15.505,11.4,14.4,1,11.4,9.6,2,11.4,8.495,10.505,7.6,9.4,7.6,3;1:0,11.4,7.5,1,16,7.5,2,17.1,7.5,18,8.4,18,9.5,1,18,14.5,2,18,15.6,17.1,16.5,16,16.5,1,11.4,16.5", // ExtendEnd
        "0:0,10.6,4.2,1,18,11.6,1,11.8,17.8,2,11.022,18.562,9.778,18.562,9,17.8,1,4.4,13.2,2,3.638,12.422,3.638,11.178,4.4,10.4,3;7:0,22.736,17.6,2,22.736,19.111,21.511,20.336,20,20.336,2,18.489,20.336,17.264,19.111,17.264,17.6,2,17.264,16.089,18.489,14.864,20,14.864,2,21.511,14.864,22.736,16.089,22.736,17.6,3", // ColorFill
        "0:0,7.5,4.5,1,15.5,4.5,2,17.157,4.5,18.5,5.843,18.5,7.5,1,18.5,15.5,2,18.5,17.157,17.157,18.5,15.5,18.5,1,7.5,18.5,2,5.843,18.5,4.5,17.157,4.5,15.5,1,4.5,7.5,2,4.5,5.843,5.843,4.5,7.5,4.5;7:0,22.378,19.3,2,22.378,21,21,22.378,19.3,22.378,2,17.6,22.378,16.222,21,16.222,19.3,2,16.222,17.6,17.6,16.222,19.3,16.222,2,21,16.222,22.378,17.6,22.378,19.3,3", // BorderShadow
        "0:0,12,4,2,7.582,4,4,7.582,4,12,2,4,16.418,7.582,20,12,20,2,16.418,20,20,16.418,20,12,2,20,7.582,16.418,4,12,4,0,12,4.4,1,12,19.6;7:0,18.508,12,2,18.508,13.385,17.385,14.508,16,14.508,2,14.615,14.508,13.492,13.385,13.492,12,2,13.492,10.615,14.615,9.492,16,9.492,2,17.385,9.492,18.508,10.615,18.508,12,3", // BlendOpacity
        "0:0,8,4,1,16,4,2,18.209,4,20,5.791,20,8,1,20,16,2,20,18.209,18.209,20,16,20,1,8,20,2,5.791,20,4,18.209,4,16,1,4,8,2,4,5.791,5.791,4,8,4;7:0,16.218,12,2,16.218,14.33,14.33,16.218,12,16.218,2,9.67,16.218,7.782,14.33,7.782,12,2,7.782,9.67,9.67,7.782,12,7.782,2,14.33,7.782,16.218,9.67,16.218,12,3", // Mask
        "0:0,12,3.6,1,12,8,0,12,16,1,12,20.4,0,3.6,12,1,8,12,0,16,12,1,20.4,12,0,9.8,5.4,1,12,3.2,1,14.2,5.4,0,9.8,18.6,1,12,20.8,1,14.2,18.6,0,5.4,9.8,1,3.2,12,1,5.4,14.2,0,18.6,9.8,1,20.8,12,1,18.6,14.2;7:0,14.622,12,2,14.622,13.448,13.448,14.622,12,14.622,2,10.552,14.622,9.378,13.448,9.378,12,2,9.378,10.552,10.552,9.378,12,9.378,2,13.448,9.378,14.622,10.552,14.622,12,3", // MoveTransform
        "0:0,4,19,2,5,12,9,15.5,11,12,2,13,8.5,13,6.4,16,5.4;7:0,21.706,5.4,2,21.706,7.226,20.226,8.706,18.4,8.706,2,16.574,8.706,15.094,7.226,15.094,5.4,2,15.094,3.574,16.574,2.094,18.4,2.094,2,20.226,2.094,21.706,3.574,21.706,5.4,3", // MotionSculpt
        "0:0,3.8,7.2,1,3.8,5,1,15.6,5,1,15.6,7.2;0:0,9.7,5,1,9.7,19.4;0:0,7.4,19.4,1,12,19.4;0:0,19.6,6.4,1,19.6,19.6;0:0,17.6,5,2,18.7,5,19.6,5.6,19.6,6.4,2,19.6,5.6,20.5,5,21.6,5;0:0,17.6,21,2,18.7,21,19.6,20.4,19.6,19.6,2,19.6,20.4,20.5,21,21.6,21", // EditText
        "0:0,4.5,18.5,2,9,5,15,19,19.5,5.5;0:0,12,12,1,16.6,9.2;2:0,3.4,16.3,1,5.6,16.3,2,6.208,16.3,6.7,16.792,6.7,17.4,1,6.7,19.6,2,6.7,20.208,6.208,20.7,5.6,20.7,1,3.4,20.7,2,2.792,20.7,2.3,20.208,2.3,19.6,1,2.3,17.4,2,2.3,16.792,2.792,16.3,3.4,16.3,3;2:0,18.4,3.3,1,20.6,3.3,2,21.208,3.3,21.7,3.792,21.7,4.4,1,21.7,6.6,2,21.7,7.208,21.208,7.7,20.6,7.7,1,18.4,7.7,2,17.792,7.7,17.3,7.208,17.3,6.6,1,17.3,4.4,2,17.3,3.792,17.792,3.3,18.4,3.3,3;2:0,14.2,12,2,14.2,13.215,13.215,14.2,12,14.2,2,10.785,14.2,9.8,13.215,9.8,12,2,9.8,10.785,10.785,9.8,12,9.8,2,13.215,9.8,14.2,10.785,14.2,12,3;2:0,18.5,8.8,2,18.5,9.518,17.918,10.1,17.2,10.1,2,16.482,10.1,15.9,9.518,15.9,8.8,2,15.9,8.082,16.482,7.5,17.2,7.5,2,17.918,7.5,18.5,8.082,18.5,8.8,3", // EditPoints
        "0:0,5,19,1,6,15.4,1,14,7.4,1,16.6,10,1,8.6,18,3,0,12.8,6.2,1,17.8,11.2;7:0,21.078,5.9,2,21.078,7.6,19.7,8.978,18,8.978,2,16.3,8.978,14.922,7.6,14.922,5.9,2,14.922,4.2,16.3,2.822,18,2.822,2,19.7,2.822,21.078,4.2,21.078,5.9,3", // EditDrawing
        "0:0,9.4,4.2,2,6.418,4.2,4,6.618,4,9.6,2,4,12.582,6.418,15,9.4,15,0,12.5,9.2,1,17.8,9.2,2,19.015,9.2,20,10.185,20,11.4,1,20,17.3,2,20,18.515,19.015,19.5,17.8,19.5,1,11.9,19.5,2,10.685,19.5,9.7,18.515,9.7,17.3,1,9.7,14;7:0,15.336,6.4,2,15.336,7.911,14.111,9.136,12.6,9.136,2,11.089,9.136,9.864,7.911,9.864,6.4,2,9.864,4.889,11.089,3.664,12.6,3.664,2,14.111,3.664,15.336,4.889,15.336,6.4,3", // EditShape
        "0:0,12,3.4,1,20.6,8,1,12,12.6,1,3.4,8,3;0:0,3.4,12.2,1,12,16.8,1,20.6,12.2;0:0,3.4,16.2,1,12,20.8,1,20.6,16.2", // Group
        "0:0,5.5,6.6,1,18.5,6.6,2,20.157,6.6,21.5,7.943,21.5,9.6,1,21.5,17,2,21.5,18.657,20.157,20,18.5,20,1,5.5,20,2,3.843,20,2.5,18.657,2.5,17,1,2.5,9.6,2,2.5,7.943,3.843,6.6,5.5,6.6,3;0:0,8,6.6,1,9.3,4.4,1,14.7,4.4,1,16,6.6;0:0,16,13.3,2,16,15.509,14.209,17.3,12,17.3,2,9.791,17.3,8,15.509,8,13.3,2,8,11.091,9.791,9.3,12,9.3,2,14.209,9.3,16,11.091,16,13.3,3;2:0,19.2,9.6,2,19.2,10.208,18.708,10.7,18.1,10.7,2,17.492,10.7,17,10.208,17,9.6,2,17,8.992,17.492,8.5,18.1,8.5,2,18.708,8.5,19.2,8.992,19.2,9.6,3", // Camera
        "0:0,7.475,13.925,2,4.975,11.426,4.975,7.374,7.475,4.875,2,9.974,2.375,14.026,2.375,16.525,4.875,2,19.025,7.374,19.025,11.426,16.525,13.925,1,14.8,16.6,1,9.2,16.6,3;0:0,9.4,19.3,1,14.6,19.3;0:0,10.4,21.6,1,13.6,21.6", // Light
        "2:0,12.4,7.4,2,12.848,9.752,14.248,11.152,16.6,11.6,2,14.248,12.048,12.848,13.448,12.4,15.8,2,11.952,13.448,10.552,12.048,8.2,11.6,2,10.552,11.152,11.952,9.752,12.4,7.4,3;2:0,7.8,6.4,2,7.8,7.615,6.815,8.6,5.6,8.6,2,4.385,8.6,3.4,7.615,3.4,6.4,2,3.4,5.185,4.385,4.2,5.6,4.2,2,6.815,4.2,7.8,5.185,7.8,6.4,3;2:0,20.1,5.2,2,20.1,6.028,19.428,6.7,18.6,6.7,2,17.772,6.7,17.1,6.028,17.1,5.2,2,17.1,4.372,17.772,3.7,18.6,3.7,2,19.428,3.7,20.1,4.372,20.1,5.2,3;2:0,21.4,16.6,2,21.4,17.925,20.325,19,19,19,2,17.675,19,16.6,17.925,16.6,16.6,2,16.6,15.275,17.675,14.2,19,14.2,2,20.325,14.2,21.4,15.275,21.4,16.6,3;2:0,9.2,18.4,2,9.2,19.284,8.484,20,7.6,20,2,6.716,20,6,19.284,6,18.4,2,6,17.516,6.716,16.8,7.6,16.8,2,8.484,16.8,9.2,17.516,9.2,18.4,3;2:0,4.9,13,2,4.9,13.608,4.408,14.1,3.8,14.1,2,3.192,14.1,2.7,13.608,2.7,13,2,2.7,12.392,3.192,11.9,3.8,11.9,2,4.408,11.9,4.9,12.392,4.9,13,3", // Particles
        "0:0,12,3.4,1,19.4,7.6,1,19.4,16.4,1,12,20.6,1,4.6,16.4,1,4.6,7.6,3,0,4.8,7.8,1,12,12,1,19.2,7.8,0,12,12,1,12,20.3", // Material
        "0:0,4.5,19.5,1,14,10,0,18,13.4,1,18,16.6,0,16.4,15,1,19.6,15,0,8,4.2,1,8,7.4,0,6.4,5.8,1,9.6,5.8;7:0,19.764,7.2,2,19.764,8.837,18.437,10.164,16.8,10.164,2,15.163,10.164,13.836,8.837,13.836,7.2,2,13.836,5.563,15.163,4.236,16.8,4.236,2,18.437,4.236,19.764,5.563,19.764,7.2,3", // Presets
        "0:0,10,5.4,2,10.9,10,12,11.1,16.6,12,2,12,12.9,10.9,14,10,18.6,2,9.1,14,8,12.9,3.4,12,2,8,11.1,9.1,10,10,5.4;7:0,21.336,5.6,2,21.336,7.111,20.111,8.336,18.6,8.336,2,17.089,8.336,15.864,7.111,15.864,5.6,2,15.864,4.089,17.089,2.864,18.6,2.864,2,20.111,2.864,21.336,4.089,21.336,5.6,3", // Effects
        "0:0,6,5,1,18,5,2,19.657,5,21,6.343,21,8,1,21,16,2,21,17.657,19.657,19,18,19,1,6,19,2,4.343,19,3,17.657,3,16,1,3,8,2,3,6.343,4.343,5,6,5,3;0:0,13.8,5,1,10.2,19", // CutTransition
        "0:0,5.2,3.2,1,8.8,3.2,2,9.905,3.2,10.8,4.095,10.8,5.2,1,10.8,8.8,2,10.8,9.905,9.905,10.8,8.8,10.8,1,5.2,10.8,2,4.095,10.8,3.2,9.905,3.2,8.8,1,3.2,5.2,2,3.2,4.095,4.095,3.2,5.2,3.2,3;0:0,15.2,3.2,1,18.8,3.2,2,19.905,3.2,20.8,4.095,20.8,5.2,1,20.8,8.8,2,20.8,9.905,19.905,10.8,18.8,10.8,1,15.2,10.8,2,14.095,10.8,13.2,9.905,13.2,8.8,1,13.2,5.2,2,13.2,4.095,14.095,3.2,15.2,3.2,3;0:0,5.2,13.2,1,8.8,13.2,2,9.905,13.2,10.8,14.095,10.8,15.2,1,10.8,18.8,2,10.8,19.905,9.905,20.8,8.8,20.8,1,5.2,20.8,2,4.095,20.8,3.2,19.905,3.2,18.8,1,3.2,15.2,2,3.2,14.095,4.095,13.2,5.2,13.2,3;0:0,15.2,13.2,1,18.8,13.2,2,19.905,13.2,20.8,14.095,20.8,15.2,1,20.8,18.8,2,20.8,19.905,19.905,20.8,18.8,20.8,1,15.2,20.8,2,14.095,20.8,13.2,19.905,13.2,18.8,1,13.2,15.2,2,13.2,14.095,14.095,13.2,15.2,13.2,3", // Ungroup
        "0:0,6,9,1,12,15,1,18,9", // ChevronDown
        "0:0,6,15,1,12,9,1,18,15", // ChevronUp
        "0:0,15,5.5,1,8.5,12,1,15,18.5", // ChevronLeft
        "0:0,9,5.5,1,15.5,12,1,9,18.5", // ChevronRight
        "0:0,12.2,6,1,6.2,12,1,12.2,18;0:0,18.6,6,1,12.6,12,1,18.6,18", // ChevronLeft2
        "0:0,12,20,1,12,4.5;0:0,15.535,8.035,1,12,4.5,1,8.465,8.035", // ArrowUp
        "0:0,12,4,1,12,19.5;0:0,8.465,15.965,1,12,19.5,1,15.535,15.965", // ArrowDown
        "0:0,4,12,1,20,12;0:0,6.828,9.172,1,4,12,1,6.828,14.828;0:0,17.172,14.828,1,20,12,1,17.172,9.172", // ArrowLeftRight
        "0:0,8,5,1,8,19,0,4.8,8.2,1,8,5,1,11.2,8.2,0,16,19,1,16,5,0,12.8,15.8,1,16,19,1,19.2,15.8", // ArrowUpArrowDown
        "0:0,4,8,1,20,8;0:0,17.313,10.687,1,20,8,1,17.313,5.313;0:0,20,16,1,4,16;0:0,6.687,13.313,1,4,16,1,6.687,18.687", // Swap
        "0:0,4.2,5,1,4.2,19;0:0,20,12,1,8.5,12;0:0,11.611,8.889,1,8.5,12,1,11.611,15.111", // ArrowLeftToLine
        "0:0,19.8,5,1,19.8,19;0:0,4,12,1,15.5,12;0:0,12.389,8.889,1,15.5,12,1,12.389,15.111", // ArrowRightToLine
        "0:0,19,4.2,1,5,4.2;0:0,12,20,1,12,8.5;0:0,15.111,11.611,1,12,8.5,1,8.889,11.611", // ArrowUpToLine
        "0:0,5,19.8,1,19,19.8;0:0,12,4,1,12,15.5;0:0,8.889,12.389,1,12,15.5,1,15.111,12.389", // ArrowDownToLine
        "0:0,19.5,6,1,11,6,2,8.8,6,7,7.8,7,10,1,7,19;0:0,4.172,16.172,1,7,19,1,9.828,16.172", // ArrowTurnLeftDown
        "0:0,5,19.5,1,5,12,2,5,9.8,6.8,8,9,8,1,19,8;0:0,16.172,10.828,1,19,8,1,16.172,5.172", // ArrowTurnUpRight
        "0:0,5.447,7.811,2,7.449,4.951,11.076,3.72,14.406,4.77,2,17.736,5.82,20,8.908,20,12.4,2,20,15.892,17.736,18.98,14.406,20.03,2,11.076,21.08,7.449,19.849,5.447,16.989;0:0,4.739,3.875,1,5.447,7.811,1,9.384,7.103", // Reset
        "0:0,4.5,11.5,1,4.5,9.5,2,4.5,7.6,6.1,6,8,6,1,19,6;0:0,16.313,8.687,1,19,6,1,16.313,3.313;0:0,19.5,12.5,1,19.5,14.5,2,19.5,16.4,17.9,18,16,18,1,5,18;0:0,7.687,15.313,1,5,18,1,7.687,20.687", // Loop
        "0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,8.4,8.4,1,15.6,15.6;0:0,11.4,15.6,1,15.6,15.6,1,15.6,11.4", // SquareArrowDownRight
        "0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.6,12,1,16.4,12;0:0,9.721,9.879,1,7.6,12,1,9.721,14.121;0:0,14.279,14.121,1,16.4,12,1,14.279,9.879", // SquareArrowLeftRight
        "0:0,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,3;0:0,12,7.6,1,12,16.4;0:0,14.121,9.721,1,12,7.6,1,9.879,9.721;0:0,9.879,14.279,1,12,16.4,1,14.121,14.279", // SquareArrowUpDown
        "0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,16.5,12,1,7.8,12;0:0,10.346,9.454,1,7.8,12,1,10.346,14.546", // SquareArrowLeft
        "0:0,16.5,3.5,1,7.5,3.5,2,5.291,3.5,3.5,5.291,3.5,7.5,1,3.5,16.5,2,3.5,18.709,5.291,20.5,7.5,20.5,1,16.5,20.5,2,18.709,20.5,20.5,18.709,20.5,16.5,1,20.5,7.5,2,20.5,5.291,18.709,3.5,16.5,3.5,3;0:0,7.5,12,1,16.2,12;0:0,13.654,9.454,1,16.2,12,1,13.654,14.546", // SquareArrowRight
        "0:0,8.2,9.5,1,7.3,9.5,2,5.75,9.5,4.5,10.75,4.5,12.3,1,4.5,18.2,2,4.5,19.75,5.75,21,7.3,21,1,16.7,21,2,18.25,21,19.5,19.75,19.5,18.2,1,19.5,12.3,2,19.5,10.75,18.25,9.5,16.7,9.5,1,15.8,9.5;0:0,12,15,1,12,2.8;0:0,14.687,5.487,1,12,2.8,1,9.313,5.487", // Share
        "0:0,7.5,2.8,1,13.8,2.8,1,18.8,7.8,1,18.8,19.2,2,18.8,20.3,17.9,21.2,16.8,21.2,1,7.5,21.2,2,6.4,21.2,5.5,20.3,5.5,19.2,1,5.5,4.8,2,5.5,3.7,6.4,2.8,7.5,2.8,3;0:0,13.8,2.8,1,13.8,6.8,2,13.8,7.35,14.25,7.8,14.8,7.8,1,18.8,7.8;0:0,12,18,1,12,11;0:0,14.263,13.263,1,12,11,1,9.737,13.263", // DocExport
        "0:0,12,4,1,12,14,0,8,10.5,1,12,14.5,1,16,10.5,0,5,19.5,1,19,19.5", // Download
        "0:0,6.6,18.6,2,4.1,18.6,2.2,16.7,2.2,14.3,2,2.2,12.2,3.7,10.5,5.7,10.2,2,6.3,7.2,8.9,5,12,5,2,15.1,5,17.6,7.1,18.3,10,2,20.4,10.3,21.8,12.1,21.8,14.2,2,21.8,16.6,20,18.6,17.6,18.6,3;0:0,12,9.6,1,12,16;0:0,9.879,13.879,1,12,16,1,14.121,13.879", // CloudDownload
        "2:0,6.2,8.8,1,17.8,8.8,1,12,15.6,3", // TriangleDown
        "2:0,8.8,6.2,1,15.6,12,1,8.8,17.8,3", // TriangleRight
        "0:0,13.6,10.4,1,19.6,4.4;0:0,14,4.4,1,19.6,4.4,1,19.6,10;0:0,10.4,13.6,1,4.4,19.6;0:0,4.4,14,1,4.4,19.6,1,10,19.6", // Fullscreen
        "0:0,19.6,4.4,1,14,10;0:0,14,4.8,1,14,10,1,19.2,10;0:0,4.4,19.6,1,10,14;0:0,4.8,14,1,10,14,1,10,19.2", // FullscreenExit
        "0:0,5.7,5,1,18.3,5,2,20.067,5,21.5,6.433,21.5,8.2,1,21.5,15.8,2,21.5,17.567,20.067,19,18.3,19,1,5.7,19,2,3.933,19,2.5,17.567,2.5,15.8,1,2.5,8.2,2,2.5,6.433,3.933,5,5.7,5,3;0:0,13.4,8.6,1,16.4,8.6,1,16.4,11.6;0:0,16.4,8.6,1,13.2,11.8;0:0,10.6,15.4,1,7.6,15.4,1,7.6,12.4;0:0,7.6,15.4,1,10.8,12.2", // RectExpand
        "0:0,13,3.8,1,17,3.8,2,18.8,3.8,20.2,5.2,20.2,7,1,20.2,17,2,20.2,18.8,18.8,20.2,17,20.2,1,13,20.2;0:0,15.5,12,1,4,12;0:0,6.828,9.172,1,4,12,1,6.828,14.828", // Exit
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;2:0,9.8,7.8,1,16.6,12,1,9.8,16.2,3", // PlayCircle
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,9.6,8.2,1,9.6,15.8;0:0,14.4,8.2,1,14.4,15.8", // PauseCircle
        "0:0,6,5,1,18,5,2,19.933,5,21.5,6.567,21.5,8.5,1,21.5,15.5,2,21.5,17.433,19.933,19,18,19,1,6,19,2,4.067,19,2.5,17.433,2.5,15.5,1,2.5,8.5,2,2.5,6.567,4.067,5,6,5,3;2:0,10,9,1,15.6,12,1,10,15,3", // PlayRectangle
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3", // Circle
        "2:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3", // CircleFill
        "0:0,7.4,4,1,16.6,4,2,18.478,4,20,5.522,20,7.4,1,20,16.6,2,20,18.478,18.478,20,16.6,20,1,7.4,20,2,5.522,20,4,18.478,4,16.6,1,4,7.4,2,4,5.522,5.522,4,7.4,4,3", // Square
        "2:0,7.4,4,1,16.6,4,2,18.478,4,20,5.522,20,7.4,1,20,16.6,2,20,18.478,18.478,20,16.6,20,1,7.4,20,2,5.522,20,4,18.478,4,16.6,1,4,7.4,2,4,5.522,5.522,4,7.4,4,3", // SquareFill
        "0:0,12,3,1,21,12,1,12,21,1,3,12,3", // Rhombus
        "2:0,12,3,1,21,12,1,12,21,1,3,12,3", // RhombusFill
        "0:0,12,2.6,1,19.2,12,1,12,21.4,1,4.8,12,3", // Diamond
        "2:0,12,2.6,1,19.2,12,1,12,21.4,1,4.8,12,3", // DiamondFill
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,15.4,12,2,15.4,13.878,13.878,15.4,12,15.4,2,10.122,15.4,8.6,13.878,8.6,12,2,8.6,10.122,10.122,8.6,12,8.6,2,13.878,8.6,15.4,10.122,15.4,12,3", // SoloOff
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;2:0,16,12,2,16,14.209,14.209,16,12,16,2,9.791,16,8,14.209,8,12,2,8,9.791,9.791,8,12,8,2,14.209,8,16,9.791,16,12,3", // SoloOn
        "0:0,12,3.2,1,14.527,9.321,1,21.13,9.833,1,16.09,14.129,1,17.643,20.567,1,12,17.1,1,6.357,20.567,1,7.91,14.129,1,2.87,9.833,1,9.473,9.321,3", // Star
        "2:0,12,3.2,1,14.527,9.321,1,21.13,9.833,1,16.09,14.129,1,17.643,20.567,1,12,17.1,1,6.357,20.567,1,7.91,14.129,1,2.87,9.833,1,9.473,9.321,3", // StarFill
        "0:0,12,20.6,2,12,20.6,2.8,15.3,2.8,9.1,2,2.8,6.3,5,4.2,7.7,4.2,2,9.5,4.2,11.1,5.2,12,6.7,2,12.9,5.2,14.5,4.2,16.3,4.2,2,19,4.2,21.2,6.3,21.2,9.1,2,21.2,15.3,12,20.6,12,20.6,3", // Heart
        "2:0,12,20.6,2,12,20.6,2.8,15.3,2.8,9.1,2,2.8,6.3,5,4.2,7.7,4.2,2,9.5,4.2,11.1,5.2,12,6.7,2,12.9,5.2,14.5,4.2,16.3,4.2,2,19,4.2,21.2,6.3,21.2,9.1,2,21.2,15.3,12,20.6,12,20.6,3", // HeartFill
        "0:0,4.4,12.6,1,9.4,17.6,1,19.6,6.6", // Check
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckCircle
        "2:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;5:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckCircleFill
        "0:0,12,2.2,1,14.122,4.079,1,16.9,3.513,1,17.798,6.202,1,20.487,7.1,1,19.921,9.878,1,21.8,12,1,19.921,14.122,1,20.487,16.9,1,17.798,17.798,1,16.9,20.487,1,14.122,19.921,1,12,21.8,1,9.878,19.921,1,7.1,20.487,1,6.202,17.798,1,3.513,16.9,1,4.079,14.122,1,2.2,12,1,4.079,9.878,1,3.513,7.1,1,6.202,6.202,1,7.1,3.513,1,9.878,4.079,3;0:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckSeal
        "0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckSquare
        "2:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;5:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckSquareFill
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,8.8,8.8,1,15.2,15.2;0:0,15.2,8.8,1,8.8,15.2", // XCircle
        "2:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;5:0,8.8,8.8,1,15.2,15.2;5:0,15.2,8.8,1,8.8,15.2", // XCircleFill
        "0:0,12,4.2,1,12,19.8;0:0,4.2,12,1,19.8,12", // Plus
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,12,7.6,1,12,16.4;0:0,7.6,12,1,16.4,12", // PlusCircle
        "0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,12,7.8,1,12,16.2;0:0,7.8,12,1,16.2,12", // PlusSquare
        "0:0,3.6,13.4,1,3.6,6.2,2,3.6,4.76,4.76,3.6,6.2,3.6,1,13.4,3.6;0:0,11.2,8.6,1,18,8.6,2,19.436,8.6,20.6,9.764,20.6,11.2,1,20.6,18,2,20.6,19.436,19.436,20.6,18,20.6,1,11.2,20.6,2,9.764,20.6,8.6,19.436,8.6,18,1,8.6,11.2,2,8.6,9.764,9.764,8.6,11.2,8.6,3;0:0,14.6,11.6,1,14.6,17.6;0:0,11.6,14.6,1,17.6,14.6", // PlusOnSquare
        "0:0,4.2,12,1,19.8,12", // Minus
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,7.6,12,1,16.4,12", // MinusCircle
        "0:0,8.6,5,1,18.4,5,2,19.9,5,21.2,6.3,21.2,7.8,1,21.2,16.2,2,21.2,17.7,19.9,19,18.4,19,1,8.6,19,1,2.8,12,3;0:0,11.6,9.6,1,16.4,14.4;0:0,16.4,9.6,1,11.6,14.4", // DeleteLeft
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,5.8,5.8,1,18.2,18.2", // NoSign
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,12,11,1,12,16.6;2:0,13.4,7.7,2,13.4,8.473,12.773,9.1,12,9.1,2,11.227,9.1,10.6,8.473,10.6,7.7,2,10.6,6.927,11.227,6.3,12,6.3,2,12.773,6.3,13.4,6.927,13.4,7.7,3", // Info
        "2:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;5:0,12,11,1,12,16.6;6:0,13.4,7.7,2,13.4,8.473,12.773,9.1,12,9.1,2,11.227,9.1,10.6,8.473,10.6,7.7,2,10.6,6.927,11.227,6.3,12,6.3,2,12.773,6.3,13.4,6.927,13.4,7.7,3", // InfoFill
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,9.3,9.6,2,9.3,8.1,10.5,6.9,12.1,6.9,2,13.7,6.9,14.9,8.1,14.9,9.5,2,14.9,11.4,12.1,11.7,12.1,13.6;2:0,13.5,16.9,2,13.5,17.673,12.873,18.3,12.1,18.3,2,11.327,18.3,10.7,17.673,10.7,16.9,2,10.7,16.127,11.327,15.5,12.1,15.5,2,12.873,15.5,13.5,16.127,13.5,16.9,3", // Question
        "0:0,12,3.4,1,21.6,19.8,1,2.4,19.8,3;0:0,12,9.4,1,12,13.8;2:0,13.35,16.9,2,13.35,17.646,12.746,18.25,12,18.25,2,11.254,18.25,10.65,17.646,10.65,16.9,2,10.65,16.154,11.254,15.55,12,15.55,2,12.746,15.55,13.35,16.154,13.35,16.9,3", // Warning
        "0:0,6.5,4,1,17.5,4,2,19.4,4,21,5.6,21,7.5,1,21,13.5,2,21,15.4,19.4,17,17.5,17,1,11,17,1,6.5,20.6,1,6.5,17,2,4.6,17,3,15.4,3,13.5,1,3,7.5,2,3,5.6,4.6,4,6.5,4,3", // Bubble
        "0:0,6.5,4,1,17.5,4,2,19.4,4,21,5.6,21,7.5,1,21,13.5,2,21,15.4,19.4,17,17.5,17,1,11,17,1,6.5,20.6,1,6.5,17,2,4.6,17,3,15.4,3,13.5,1,3,7.5,2,3,5.6,4.6,4,6.5,4,3;0:0,12,7.4,1,12,10.8;2:0,13.25,13.6,2,13.25,14.29,12.69,14.85,12,14.85,2,11.31,14.85,10.75,14.29,10.75,13.6,2,10.75,12.91,11.31,12.35,12,12.35,2,12.69,12.35,13.25,12.91,13.25,13.6,3", // BubbleWarning
        "0:0,7.5,5,1,16.5,5,2,18.433,5,20,6.567,20,8.5,1,20,13,2,20,14.933,18.433,16.5,16.5,16.5,1,12,16.5,1,7.5,20,1,7.5,16.5,2,5.567,16.5,4,14.933,4,13,1,4,8.5,2,4,6.567,5.567,5,7.5,5,0,8,9.2,1,16,9.2,0,8,12.4,1,11.6,12.4;7:0,16.938,12.5,2,16.938,13.57,16.07,14.438,15,14.438,2,13.93,14.438,13.062,13.57,13.062,12.5,2,13.062,11.43,13.93,10.562,15,10.562,2,16.07,10.562,16.938,11.43,16.938,12.5,3", // Captions
        "0:0,3.5,8.1,1,3.5,5.9,2,3.5,4.58,4.58,3.5,5.9,3.5,1,8.1,3.5;0:0,20.5,8.1,1,20.5,5.9,2,20.5,4.58,19.42,3.5,18.1,3.5,1,15.9,3.5;0:0,3.5,15.9,1,3.5,18.1,2,3.5,19.42,4.58,20.5,5.9,20.5,1,8.1,20.5;0:0,20.5,15.9,1,20.5,18.1,2,20.5,19.42,19.42,20.5,18.1,20.5,1,15.9,20.5;2:0,14.6,12,2,14.6,13.436,13.436,14.6,12,14.6,2,10.564,14.6,9.4,13.436,9.4,12,2,9.4,10.564,10.564,9.4,12,9.4,2,13.436,9.4,14.6,10.564,14.6,12,3", // Viewfinder
        "0:0,3.5,8.1,1,3.5,5.9,2,3.5,4.58,4.58,3.5,5.9,3.5,1,8.1,3.5;0:0,20.5,8.1,1,20.5,5.9,2,20.5,4.58,19.42,3.5,18.1,3.5,1,15.9,3.5;0:0,3.5,15.9,1,3.5,18.1,2,3.5,19.42,4.58,20.5,5.9,20.5,1,8.1,20.5;0:0,20.5,15.9,1,20.5,18.1,2,20.5,19.42,19.42,20.5,18.1,20.5,1,15.9,20.5;0:0,9,8.6,1,15,8.6,2,16.105,8.6,17,9.495,17,10.6,1,17,14.2,2,17,15.305,16.105,16.2,15,16.2,1,9,16.2,2,7.895,16.2,7,15.305,7,14.2,1,7,10.6,2,7,9.495,7.895,8.6,9,8.6,3;2:0,13.8,12.4,2,13.8,13.394,12.994,14.2,12,14.2,2,11.006,14.2,10.2,13.394,10.2,12.4,2,10.2,11.406,11.006,10.6,12,10.6,2,12.994,10.6,13.8,11.406,13.8,12.4,3", // CameraViewfinder
        "0:0,5.5,7,1,13.5,7,2,14.605,7,15.5,7.895,15.5,9,1,15.5,15,2,15.5,16.105,14.605,17,13.5,17,1,5.5,17,2,4.395,17,3.5,16.105,3.5,15,1,3.5,9,2,3.5,7.895,4.395,7,5.5,7,0,15.8,11,1,20.5,8.2,1,20.5,15.8,1,15.8,13", // Videocam
        "0:0,7,5,1,17,5,2,18.657,5,20,6.343,20,8,1,20,16,2,20,17.657,18.657,19,17,19,1,7,19,2,5.343,19,4,17.657,4,16,1,4,8,2,4,6.343,5.343,5,7,5,0,10.4,9.2,1,10.4,14.8,1,15,12,3", // Film
        "0:0,7,5,1,17,5,2,18.657,5,20,6.343,20,8,1,20,16,2,20,17.657,18.657,19,17,19,1,7,19,2,5.343,19,4,17.657,4,16,1,4,8,2,4,6.343,5.343,5,7,5,0,4.6,16.6,1,9,12,1,12.6,15.4,1,15,13.4,1,19.6,17;7:0,17.88,9.2,2,17.88,10.459,16.859,11.48,15.6,11.48,2,14.341,11.48,13.32,10.459,13.32,9.2,2,13.32,7.941,14.341,6.92,15.6,6.92,2,16.859,6.92,17.88,7.941,17.88,9.2,3", // Photo
        "0:0,6.4,3,1,17.2,3,2,19.3,3,21,4.7,21,6.8,1,21,16.4;0:0,5.6,7,1,15,7,2,16.546,7,17.8,8.254,17.8,9.8,1,17.8,17.8,2,17.8,19.346,16.546,20.6,15,20.6,1,5.6,20.6,2,4.054,20.6,2.8,19.346,2.8,17.8,1,2.8,9.8,2,2.8,8.254,4.054,7,5.6,7,3;2:0,5,17.9,1,8.6,13.4,1,11.3,16.25,1,13.1,14.45,1,15.8,17.9,3", // PhotoStack
        "0:0,5.5,4.6,1,18.5,4.6,2,20.157,4.6,21.5,5.943,21.5,7.6,1,21.5,14.6,2,21.5,16.257,20.157,17.6,18.5,17.6,1,5.5,17.6,2,3.843,17.6,2.5,16.257,2.5,14.6,1,2.5,7.6,2,2.5,5.943,3.843,4.6,5.5,4.6,3;0:0,8.4,21,1,15.6,21", // Tv
        "0:0,9.5,17,1,9.5,6.8,1,19,4.6,1,19,14.2,0,9.5,9.6,1,19,7.4;7:0,10.278,17.4,2,10.278,19.1,8.9,20.478,7.2,20.478,2,5.5,20.478,4.122,19.1,4.122,17.4,2,4.122,15.7,5.5,14.322,7.2,14.322,2,8.9,14.322,10.278,15.7,10.278,17.4,3;7:0,19.678,14.8,2,19.678,16.5,18.3,17.878,16.6,17.878,2,14.9,17.878,13.522,16.5,13.522,14.8,2,13.522,13.1,14.9,11.722,16.6,11.722,2,18.3,11.722,19.678,13.1,19.678,14.8,3", // MusicNote
        "0:0,9.5,17,1,9.5,6.8,1,19,4.6,1,19,14.2,0,9.5,9.6,1,19,7.4;7:0,10.278,17.4,2,10.278,19.1,8.9,20.478,7.2,20.478,2,5.5,20.478,4.122,19.1,4.122,17.4,2,4.122,15.7,5.5,14.322,7.2,14.322,2,8.9,14.322,10.278,15.7,10.278,17.4,3;7:0,19.678,14.8,2,19.678,16.5,18.3,17.878,16.6,17.878,2,14.9,17.878,13.522,16.5,13.522,14.8,2,13.522,13.1,14.9,11.722,16.6,11.722,2,18.3,11.722,19.678,13.1,19.678,14.8,3", // MusicNotes
        "0:0,12,2.4,1,12,2.4,2,13.988,2.4,15.6,4.012,15.6,6,1,15.6,11.2,2,15.6,13.188,13.988,14.8,12,14.8,1,12,14.8,2,10.012,14.8,8.4,13.188,8.4,11.2,1,8.4,6,2,8.4,4.012,10.012,2.4,12,2.4,3;0:0,5,11.2,2,5,15.1,8.1,18.2,12,18.2,2,15.9,18.2,19,15.1,19,11.2;0:0,12,18.2,1,12,21.6", // Mic
        "0:0,3.6,10.4,1,3.6,13.6;0:0,7.7,7,1,7.7,17;0:0,11.8,3.8,1,11.8,20.2;0:0,15.9,8,1,15.9,16;0:0,20,5.8,1,20,18.2", // Waveform
        "0:0,2.4,12,1,6.4,12,1,8.6,6.2,1,12,18.6,1,14.6,9,1,16.4,12,1,21.6,12", // Pulse
        "0:0,9,3.4,1,15,3.4,1,19.6,20.6,1,4.4,20.6,3;0:0,12,15.6,1,17.2,6.4;2:0,13.7,15.6,2,13.7,16.539,12.939,17.3,12,17.3,2,11.061,17.3,10.3,16.539,10.3,15.6,2,10.3,14.661,11.061,13.9,12,13.9,2,12.939,13.9,13.7,14.661,13.7,15.6,3", // Metronome
        "0:0,6.5,2.5,1,6.5,15.5,2,6.5,16.6,7.4,17.5,8.5,17.5,1,21.5,17.5;0:0,2.5,6.5,1,15.5,6.5,2,16.6,6.5,17.5,7.4,17.5,8.5,1,17.5,21.5", // Crop
        "0:0,9.6,17.4,2,9.6,19.057,8.257,20.4,6.6,20.4,2,4.943,20.4,3.6,19.057,3.6,17.4,2,3.6,15.743,4.943,14.4,6.6,14.4,2,8.257,14.4,9.6,15.743,9.6,17.4,3;0:0,20.4,17.4,2,20.4,19.057,19.057,20.4,17.4,20.4,2,15.743,20.4,14.4,19.057,14.4,17.4,2,14.4,15.743,15.743,14.4,17.4,14.4,2,19.057,14.4,20.4,15.743,20.4,17.4,3;0:0,8.7,15.2,1,17.6,3.4;0:0,15.3,15.2,1,6.4,3.4", // Scissors
        "0:0,20.4,3.6,1,12.4,11.6;2:0,10.6,11.9,2,8.3,11.6,6.4,13.3,6.2,15.6,2,6.1,17.4,5.2,18.6,3.4,19.4,2,6,20.8,9.6,20.7,11.5,18.7,2,12.9,17.2,12.9,14.5,10.6,11.9,3", // Paintbrush
        "0:0,3.8,20.2,1,5,16,1,12.8,8.2,1,15.8,11.2,1,8,19,3;0:0,11.2,6.6,1,17.4,12.8;2:0,20.6,6.4,2,20.6,8.057,19.257,9.4,17.6,9.4,2,15.943,9.4,14.6,8.057,14.6,6.4,2,14.6,4.743,15.943,3.4,17.6,3.4,2,19.257,3.4,20.6,4.743,20.6,6.4,3", // Eyedropper
        "0:0,17.2,8.2,2,17.2,11.072,14.872,13.4,12,13.4,2,9.128,13.4,6.8,11.072,6.8,8.2,2,6.8,5.328,9.128,3,12,3,2,14.872,3,17.2,5.328,17.2,8.2,3;0:0,13.5,14.8,2,13.5,17.672,11.172,20,8.3,20,2,5.428,20,3.1,17.672,3.1,14.8,2,3.1,11.928,5.428,9.6,8.3,9.6,2,11.172,9.6,13.5,11.928,13.5,14.8,3;0:0,20.9,14.8,2,20.9,17.672,18.572,20,15.7,20,2,12.828,20,10.5,17.672,10.5,14.8,2,10.5,11.928,12.828,9.6,15.7,9.6,2,18.572,9.6,20.9,11.928,20.9,14.8,3", // ColorFilter
        "0:0,12,2.6,2,12,2.6,19.2,10.2,19.2,14.5,2,19.2,18.5,16,21.4,12,21.4,2,8,21.4,4.8,18.5,4.8,14.5,2,4.8,10.2,12,2.6,12,2.6,3", // Drop
        "2:0,12,2.6,2,12,2.6,19.2,10.2,19.2,14.5,2,19.2,18.5,16,21.4,12,21.4,2,8,21.4,4.8,18.5,4.8,14.5,2,4.8,10.2,12,2.6,12,2.6,3", // DropFill
        "0:0,3.6,18,1,8.4,6,1,13.2,18,0,5.2,14.2,1,11.6,14.2,0,20.4,12,1,20.4,18,0,20.4,15,2,20.4,16.602,19.102,17.9,17.5,17.9,2,15.898,17.9,14.6,16.602,14.6,15,2,14.6,13.398,15.898,12.1,17.5,12.1,2,19.102,12.1,20.4,13.398,20.4,15;7:0,22.48,7.4,2,22.48,8.659,21.459,9.68,20.2,9.68,2,18.941,9.68,17.92,8.659,17.92,7.4,2,17.92,6.141,18.941,5.12,20.2,5.12,2,21.459,5.12,22.48,6.141,22.48,7.4,3", // TextFormat
        "0:0,3.4,15.4,2,6,9,8,7,9.6,9.2,2,11.1,11.4,8.4,17,10.8,17.6,2,13.2,18.2,14.6,9,17,9.4,2,19.4,9.8,18,15.2,20.6,15.2", // Squiggle
        "0:0,7.5,12.6,1,7.5,7,2,7.5,6.2,8.2,5.5,9,5.5,2,9.8,5.5,10.5,6.2,10.5,7,1,10.5,4.8,2,10.5,4,11.2,3.3,12,3.3,2,12.8,3.3,13.5,4,13.5,4.8,1,13.5,5.8,2,13.5,5,14.2,4.3,15,4.3,2,15.8,4.3,16.5,5,16.5,5.8,1,16.5,9,2,16.5,8.2,17.2,7.5,18,7.5,2,18.8,7.5,19.5,8.2,19.5,9,1,19.5,14.4,2,19.5,18.2,16.8,20.8,13.2,20.8,2,10.8,20.8,9.2,19.8,8,18.2,1,4.6,13.9,2,4,13.1,4.2,12.1,5,11.6,2,5.8,11.1,6.8,11.4,7.3,12.1,3", // Hand
        "0:0,13.6,2.4,1,5.2,13.6,1,11.4,13.6,1,10.4,21.6,1,18.8,10.4,1,12.6,10.4,3", // Bolt
        "0:0,12,3,1,12,21;0:0,9.4,4.4,1,12,6.6,1,14.6,4.4;0:0,9.4,19.6,1,12,17.4,1,14.6,19.6;0:0,19.794,7.5,1,4.206,16.5;0:0,17.282,5.948,1,16.677,9.3,1,19.882,10.452;0:0,4.118,13.548,1,7.323,14.7,1,6.718,18.052;0:0,19.794,16.5,1,4.206,7.5;0:0,19.882,13.548,1,16.677,14.7,1,17.282,18.052;0:0,6.718,5.948,1,7.323,9.3,1,4.118,10.452", // Snow
        "0:0,20.609,7.351,2,21.265,9.799,20.195,12.382,18,13.65,2,15.805,14.917,13.032,14.552,11.24,12.76,2,9.448,10.968,9.083,8.195,10.35,6,2,11.618,3.805,14.201,2.735,16.649,3.391,1,16.6,7.4,1,20.609,7.351;0:0,4.2,19.8,1,11.2,12.8", // Wrench
        "0:0,4,6.5,1,20,6.5,0,4,12,1,20,12,0,4,17.5,1,20,17.5;7:0,17.736,6.5,2,17.736,8.011,16.511,9.236,15,9.236,2,13.489,9.236,12.264,8.011,12.264,6.5,2,12.264,4.989,13.489,3.764,15,3.764,2,16.511,3.764,17.736,4.989,17.736,6.5,3;7:0,11.236,12,2,11.236,13.511,10.011,14.736,8.5,14.736,2,6.989,14.736,5.764,13.511,5.764,12,2,5.764,10.489,6.989,9.264,8.5,9.264,2,10.011,9.264,11.236,10.489,11.236,12,3;7:0,16.736,17.5,2,16.736,19.011,15.511,20.236,14,20.236,2,12.489,20.236,11.264,19.011,11.264,17.5,2,11.264,15.989,12.489,14.764,14,14.764,2,15.511,14.764,16.736,15.989,16.736,17.5,3", // Sliders
        "0:0,6,3.4,1,18,3.4,2,19.436,3.4,20.6,4.564,20.6,6,1,20.6,11,2,20.6,12.436,19.436,13.6,18,13.6,1,6,13.6,2,4.564,13.6,3.4,12.436,3.4,11,1,3.4,6,2,3.4,4.564,4.564,3.4,6,3.4,3;0:0,3.4,18.6,1,20.6,18.6;2:0,16.5,18.6,2,16.5,19.981,15.381,21.1,14,21.1,2,12.619,21.1,11.5,19.981,11.5,18.6,2,11.5,17.219,12.619,16.1,14,16.1,2,15.381,16.1,16.5,17.219,16.5,18.6,3", // SliderBelowRect
        "0:0,19.8,13.6,2,19.8,17.908,16.308,21.4,12,21.4,2,7.692,21.4,4.2,17.908,4.2,13.6,2,4.2,9.292,7.692,5.8,12,5.8,2,16.308,5.8,19.8,9.292,19.8,13.6,3;0:0,9.8,2.6,1,14.2,2.6;0:0,12,2.6,1,12,5.8;0:0,12,13.6,1,15.2,10.4", // Timer
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,12,6.8,1,12,12,1,15.6,14.2", // Clock
        "0:0,3.8,16,2,3.8,10.6,7.4,7,12,7,2,16.6,7,20.2,10.6,20.2,16,3;0:0,7,16,1,7,19.2;0:0,17,16,1,17,19.2;2:0,22.8,12.4,2,22.8,13.394,21.994,14.2,21,14.2,2,20.006,14.2,19.2,13.394,19.2,12.4,2,19.2,11.406,20.006,10.6,21,10.6,2,21.994,10.6,22.8,11.406,22.8,12.4,3;0:0,12,7,1,12,16", // Tortoise
        "0:0,7.5,11,1,12.9,11,2,15.275,11,17.2,12.925,17.2,15.3,1,17.2,15.3,2,17.2,17.675,15.275,19.6,12.9,19.6,1,7.5,19.6,2,5.125,19.6,3.2,17.675,3.2,15.3,1,3.2,15.3,2,3.2,12.925,5.125,11,7.5,11,3;0:0,20.8,10.6,2,20.8,12.367,19.367,13.8,17.6,13.8,2,15.833,13.8,14.4,12.367,14.4,10.6,2,14.4,8.833,15.833,7.4,17.6,7.4,2,19.367,7.4,20.8,8.833,20.8,10.6,3;0:0,16.4,7.6,1,14.8,2.8;0:0,19.2,7.7,1,19.8,2.9;2:0,4.1,13.4,2,4.1,14.118,3.518,14.7,2.8,14.7,2,2.082,14.7,1.5,14.118,1.5,13.4,2,1.5,12.682,2.082,12.1,2.8,12.1,2,3.518,12.1,4.1,12.682,4.1,13.4,3", // Hare
        "0:0,6,8,1,18,8,2,19.657,8,21,9.343,21,11,1,21,17.6,2,21,19.257,19.657,20.6,18,20.6,1,6,20.6,2,4.343,20.6,3,19.257,3,17.6,1,3,11,2,3,9.343,4.343,8,6,8,3;0:0,5.6,5,1,18.4,5;0:0,8.2,2.2,1,15.8,2.2", // RectStack
        "0:0,3.8,5.4,1,6.4,5.4,2,7.173,5.4,7.8,6.027,7.8,6.8,1,7.8,9.8,2,7.8,10.573,7.173,11.2,6.4,11.2,1,3.8,11.2,2,3.027,11.2,2.4,10.573,2.4,9.8,1,2.4,6.8,2,2.4,6.027,3.027,5.4,3.8,5.4,3;0:0,10.7,5.4,1,13.3,5.4,2,14.073,5.4,14.7,6.027,14.7,6.8,1,14.7,9.8,2,14.7,10.573,14.073,11.2,13.3,11.2,1,10.7,11.2,2,9.927,11.2,9.3,10.573,9.3,9.8,1,9.3,6.8,2,9.3,6.027,9.927,5.4,10.7,5.4,3;0:0,17.6,5.4,1,20.2,5.4,2,20.973,5.4,21.6,6.027,21.6,6.8,1,21.6,9.8,2,21.6,10.573,20.973,11.2,20.2,11.2,1,17.6,11.2,2,16.827,11.2,16.2,10.573,16.2,9.8,1,16.2,6.8,2,16.2,6.027,16.827,5.4,17.6,5.4,3;0:0,3.8,12.8,1,6.4,12.8,2,7.173,12.8,7.8,13.427,7.8,14.2,1,7.8,17.2,2,7.8,17.973,7.173,18.6,6.4,18.6,1,3.8,18.6,2,3.027,18.6,2.4,17.973,2.4,17.2,1,2.4,14.2,2,2.4,13.427,3.027,12.8,3.8,12.8,3;0:0,10.7,12.8,1,13.3,12.8,2,14.073,12.8,14.7,13.427,14.7,14.2,1,14.7,17.2,2,14.7,17.973,14.073,18.6,13.3,18.6,1,10.7,18.6,2,9.927,18.6,9.3,17.973,9.3,17.2,1,9.3,14.2,2,9.3,13.427,9.927,12.8,10.7,12.8,3;0:0,17.6,12.8,1,20.2,12.8,2,20.973,12.8,21.6,13.427,21.6,14.2,1,21.6,17.2,2,21.6,17.973,20.973,18.6,20.2,18.6,1,17.6,18.6,2,16.827,18.6,16.2,17.973,16.2,17.2,1,16.2,14.2,2,16.2,13.427,16.827,12.8,17.6,12.8,3", // Grid3x2
        "0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,12,3.5,1,12,20.5;0:0,3.5,12,1,20.5,12", // Split2x2
        "0:0,6.4,3,1,17.6,3,2,19.478,3,21,4.522,21,6.4,1,21,17.6,2,21,19.478,19.478,21,17.6,21,1,6.4,21,2,4.522,21,3,19.478,3,17.6,1,3,6.4,2,3,4.522,4.522,3,6.4,3,3;0:0,9,3,1,9,21;0:0,15,3,1,15,21;0:0,3,9,1,21,9;0:0,3,15,1,21,15", // Grid
        "2:0,4.3,3.2,1,6.7,3.2,2,7.308,3.2,7.8,3.692,7.8,4.3,1,7.8,6.7,2,7.8,7.308,7.308,7.8,6.7,7.8,1,4.3,7.8,2,3.692,7.8,3.2,7.308,3.2,6.7,1,3.2,4.3,2,3.2,3.692,3.692,3.2,4.3,3.2,3;3:0,4.3,9.7,1,6.7,9.7,2,7.308,9.7,7.8,10.192,7.8,10.8,1,7.8,13.2,2,7.8,13.808,7.308,14.3,6.7,14.3,1,4.3,14.3,2,3.692,14.3,3.2,13.808,3.2,13.2,1,3.2,10.8,2,3.2,10.192,3.692,9.7,4.3,9.7,3;2:0,4.3,16.2,1,6.7,16.2,2,7.308,16.2,7.8,16.692,7.8,17.3,1,7.8,19.7,2,7.8,20.308,7.308,20.8,6.7,20.8,1,4.3,20.8,2,3.692,20.8,3.2,20.308,3.2,19.7,1,3.2,17.3,2,3.2,16.692,3.692,16.2,4.3,16.2,3;3:0,10.8,3.2,1,13.2,3.2,2,13.808,3.2,14.3,3.692,14.3,4.3,1,14.3,6.7,2,14.3,7.308,13.808,7.8,13.2,7.8,1,10.8,7.8,2,10.192,7.8,9.7,7.308,9.7,6.7,1,9.7,4.3,2,9.7,3.692,10.192,3.2,10.8,3.2,3;2:0,10.8,9.7,1,13.2,9.7,2,13.808,9.7,14.3,10.192,14.3,10.8,1,14.3,13.2,2,14.3,13.808,13.808,14.3,13.2,14.3,1,10.8,14.3,2,10.192,14.3,9.7,13.808,9.7,13.2,1,9.7,10.8,2,9.7,10.192,10.192,9.7,10.8,9.7,3;3:0,10.8,16.2,1,13.2,16.2,2,13.808,16.2,14.3,16.692,14.3,17.3,1,14.3,19.7,2,14.3,20.308,13.808,20.8,13.2,20.8,1,10.8,20.8,2,10.192,20.8,9.7,20.308,9.7,19.7,1,9.7,17.3,2,9.7,16.692,10.192,16.2,10.8,16.2,3;2:0,17.3,3.2,1,19.7,3.2,2,20.308,3.2,20.8,3.692,20.8,4.3,1,20.8,6.7,2,20.8,7.308,20.308,7.8,19.7,7.8,1,17.3,7.8,2,16.692,7.8,16.2,7.308,16.2,6.7,1,16.2,4.3,2,16.2,3.692,16.692,3.2,17.3,3.2,3;3:0,17.3,9.7,1,19.7,9.7,2,20.308,9.7,20.8,10.192,20.8,10.8,1,20.8,13.2,2,20.8,13.808,20.308,14.3,19.7,14.3,1,17.3,14.3,2,16.692,14.3,16.2,13.808,16.2,13.2,1,16.2,10.8,2,16.2,10.192,16.692,9.7,17.3,9.7,3;2:0,17.3,16.2,1,19.7,16.2,2,20.308,16.2,20.8,16.692,20.8,17.3,1,20.8,19.7,2,20.8,20.308,20.308,20.8,19.7,20.8,1,17.3,20.8,2,16.692,20.8,16.2,20.308,16.2,19.7,1,16.2,17.3,2,16.2,16.692,16.692,16.2,17.3,16.2,3", // PixelGrid
        "2:0,6.9,5,2,6.9,6.049,6.049,6.9,5,6.9,2,3.951,6.9,3.1,6.049,3.1,5,2,3.1,3.951,3.951,3.1,5,3.1,2,6.049,3.1,6.9,3.951,6.9,5,3;2:0,6.9,12,2,6.9,13.049,6.049,13.9,5,13.9,2,3.951,13.9,3.1,13.049,3.1,12,2,3.1,10.951,3.951,10.1,5,10.1,2,6.049,10.1,6.9,10.951,6.9,12,3;2:0,6.9,19,2,6.9,20.049,6.049,20.9,5,20.9,2,3.951,20.9,3.1,20.049,3.1,19,2,3.1,17.951,3.951,17.1,5,17.1,2,6.049,17.1,6.9,17.951,6.9,19,3;2:0,13.9,5,2,13.9,6.049,13.049,6.9,12,6.9,2,10.951,6.9,10.1,6.049,10.1,5,2,10.1,3.951,10.951,3.1,12,3.1,2,13.049,3.1,13.9,3.951,13.9,5,3;2:0,13.9,12,2,13.9,13.049,13.049,13.9,12,13.9,2,10.951,13.9,10.1,13.049,10.1,12,2,10.1,10.951,10.951,10.1,12,10.1,2,13.049,10.1,13.9,10.951,13.9,12,3;2:0,13.9,19,2,13.9,20.049,13.049,20.9,12,20.9,2,10.951,20.9,10.1,20.049,10.1,19,2,10.1,17.951,10.951,17.1,12,17.1,2,13.049,17.1,13.9,17.951,13.9,19,3;2:0,20.9,5,2,20.9,6.049,20.049,6.9,19,6.9,2,17.951,6.9,17.1,6.049,17.1,5,2,17.1,3.951,17.951,3.1,19,3.1,2,20.049,3.1,20.9,3.951,20.9,5,3;2:0,20.9,12,2,20.9,13.049,20.049,13.9,19,13.9,2,17.951,13.9,17.1,13.049,17.1,12,2,17.1,10.951,17.951,10.1,19,10.1,2,20.049,10.1,20.9,10.951,20.9,12,3;2:0,20.9,19,2,20.9,20.049,20.049,20.9,19,20.9,2,17.951,20.9,17.1,20.049,17.1,19,2,17.1,17.951,17.951,17.1,19,17.1,2,20.049,17.1,20.9,17.951,20.9,19,3", // DotGrid
        "2:0,14,12,2,14,13.105,13.105,14,12,14,2,10.895,14,10,13.105,10,12,2,10,10.895,10.895,10,12,10,2,13.105,10,14,10.895,14,12,3;2:0,20.062,15.5,2,20.062,16.605,19.167,17.5,18.062,17.5,2,16.958,17.5,16.062,16.605,16.062,15.5,2,16.062,14.395,16.958,13.5,18.062,13.5,2,19.167,13.5,20.062,14.395,20.062,15.5,3;2:0,14,19,2,14,20.105,13.105,21,12,21,2,10.895,21,10,20.105,10,19,2,10,17.895,10.895,17,12,17,2,13.105,17,14,17.895,14,19,3;2:0,7.938,15.5,2,7.938,16.605,7.042,17.5,5.938,17.5,2,4.833,17.5,3.938,16.605,3.938,15.5,2,3.938,14.395,4.833,13.5,5.938,13.5,2,7.042,13.5,7.938,14.395,7.938,15.5,3;2:0,7.938,8.5,2,7.938,9.605,7.042,10.5,5.938,10.5,2,4.833,10.5,3.938,9.605,3.938,8.5,2,3.938,7.395,4.833,6.5,5.938,6.5,2,7.042,6.5,7.938,7.395,7.938,8.5,3;2:0,14,5,2,14,6.105,13.105,7,12,7,2,10.895,7,10,6.105,10,5,2,10,3.895,10.895,3,12,3,2,13.105,3,14,3.895,14,5,3;2:0,20.062,8.5,2,20.062,9.605,19.167,10.5,18.062,10.5,2,16.958,10.5,16.062,9.605,16.062,8.5,2,16.062,7.395,16.958,6.5,18.062,6.5,2,19.167,6.5,20.062,7.395,20.062,8.5,3", // DotHex
        "0:0,6.2,4,1,17.8,4,2,19.567,4,21,5.433,21,7.2,1,21,16.8,2,21,18.567,19.567,20,17.8,20,1,6.2,20,2,4.433,20,3,18.567,3,16.8,1,3,7.2,2,3,5.433,4.433,4,6.2,4,3;0:0,3,9.5,1,21,9.5;0:0,9.5,9.5,1,9.5,20", // Table
        "0:0,5.7,4,1,18.3,4,2,20.067,4,21.5,5.433,21.5,7.2,1,21.5,16.8,2,21.5,18.567,20.067,20,18.3,20,1,5.7,20,2,3.933,20,2.5,18.567,2.5,16.8,1,2.5,7.2,2,2.5,5.433,3.933,4,5.7,4,3;0:0,2.5,15,1,21.5,15", // Dock
        "0:0,4,6.5,1,20,6.5;0:0,4,12,1,20,12;0:0,4,17.5,1,20,17.5", // Lines3
        "2:0,7.3,12,2,7.3,13.16,6.36,14.1,5.2,14.1,2,4.04,14.1,3.1,13.16,3.1,12,2,3.1,10.84,4.04,9.9,5.2,9.9,2,6.36,9.9,7.3,10.84,7.3,12,3;2:0,14.1,12,2,14.1,13.16,13.16,14.1,12,14.1,2,10.84,14.1,9.9,13.16,9.9,12,2,9.9,10.84,10.84,9.9,12,9.9,2,13.16,9.9,14.1,10.84,14.1,12,3;2:0,20.9,12,2,20.9,13.16,19.96,14.1,18.8,14.1,2,17.64,14.1,16.7,13.16,16.7,12,2,16.7,10.84,17.64,9.9,18.8,9.9,2,19.96,9.9,20.9,10.84,20.9,12,3", // Ellipsis
        "2:0,14.1,5.2,2,14.1,6.36,13.16,7.3,12,7.3,2,10.84,7.3,9.9,6.36,9.9,5.2,2,9.9,4.04,10.84,3.1,12,3.1,2,13.16,3.1,14.1,4.04,14.1,5.2,3;2:0,14.1,12,2,14.1,13.16,13.16,14.1,12,14.1,2,10.84,14.1,9.9,13.16,9.9,12,2,9.9,10.84,10.84,9.9,12,9.9,2,13.16,9.9,14.1,10.84,14.1,12,3;2:0,14.1,18.8,2,14.1,19.96,13.16,20.9,12,20.9,2,10.84,20.9,9.9,19.96,9.9,18.8,2,9.9,17.64,10.84,16.7,12,16.7,2,13.16,16.7,14.1,17.64,14.1,18.8,3", // EllipsisVertical
        "0:0,10.5,4.5,2,7.186,4.5,4.5,7.186,4.5,10.5,2,4.5,13.814,7.186,16.5,10.5,16.5,2,13.814,16.5,16.5,13.814,16.5,10.5,2,16.5,7.186,13.814,4.5,10.5,4.5,0,15,15,1,19.8,19.8", // Search
        "0:0,17,10.4,2,17,14.045,14.045,17,10.4,17,2,6.755,17,3.8,14.045,3.8,10.4,2,3.8,6.755,6.755,3.8,10.4,3.8,2,14.045,3.8,17,6.755,17,10.4,3;0:0,15.2,15.2,1,20.6,20.6;0:0,10.4,7.6,1,10.4,13.2;0:0,7.6,10.4,1,13.2,10.4", // ZoomIn
        "0:0,17,10.4,2,17,14.045,14.045,17,10.4,17,2,6.755,17,3.8,14.045,3.8,10.4,2,3.8,6.755,6.755,3.8,10.4,3.8,2,14.045,3.8,17,6.755,17,10.4,3;0:0,15.2,15.2,1,20.6,20.6;0:0,7.6,10.4,1,13.2,10.4", // ZoomOut
        "0:0,12,6.4,2,10,4.9,7.4,4.4,3.2,4.7,1,3.2,18.6,2,7.4,18.3,10,18.8,12,20.3,3;0:0,12,6.4,2,14,4.9,16.6,4.4,20.8,4.7,1,20.8,18.6,2,16.6,18.3,14,18.8,12,20.3,3", // Book
        "0:0,7.5,4.4,1,16.5,4.4,2,18.157,4.4,19.5,5.743,19.5,7.4,1,19.5,18.6,2,19.5,20.257,18.157,21.6,16.5,21.6,1,7.5,21.6,2,5.843,21.6,4.5,20.257,4.5,18.6,1,4.5,7.4,2,4.5,5.743,5.843,4.4,7.5,4.4,3;2:0,10,2.4,1,14,2.4,2,14.884,2.4,15.6,3.116,15.6,4,1,15.6,5,2,15.6,5.884,14.884,6.6,14,6.6,1,10,6.6,2,9.116,6.6,8.4,5.884,8.4,5,1,8.4,4,2,8.4,3.116,9.116,2.4,10,2.4,3;0:0,8.4,11,1,15.6,11;0:0,8.4,15.2,1,13.2,15.2", // Clipboard
        "0:0,7.5,2.8,1,13.8,2.8,1,18.8,7.8,1,18.8,19.2,2,18.8,20.3,17.9,21.2,16.8,21.2,1,7.5,21.2,2,6.4,21.2,5.5,20.3,5.5,19.2,1,5.5,4.8,2,5.5,3.7,6.4,2.8,7.5,2.8,3;0:0,13.8,2.8,1,13.8,6.8,2,13.8,7.35,14.25,7.8,14.8,7.8,1,18.8,7.8;0:0,8.6,12.6,1,15.6,12.6;0:0,8.6,16.6,1,13.4,16.6", // DocText
        "0:0,4,8,2,4,6.619,5.119,5.5,6.5,5.5,1,9.5,5.5,1,11.5,7.8,1,17.5,7.8,2,18.881,7.8,20,8.919,20,10.3,1,20,16,2,20,17.381,18.881,18.5,17.5,18.5,1,6.5,18.5,2,5.119,18.5,4,17.381,4,16,3", // Folder
        "0:0,2.8,7,2,2.8,5.6,3.9,4.5,5.3,4.5,1,9.2,4.5,1,11.4,6.8,1,18.7,6.8,2,20.1,6.8,21.2,7.9,21.2,9.3,1,21.2,17,2,21.2,18.4,20.1,19.5,18.7,19.5,1,5.3,19.5,2,3.9,19.5,2.8,18.4,2.8,17,3;0:0,12,10.2,1,12,16.4;0:0,8.9,13.3,1,15.1,13.3", // FolderPlus
        "0:0,4.5,7,1,19.5,7,0,9.5,6.6,1,9.5,5.4,2,9.5,4.6,10.1,4,10.9,4,1,13.1,4,2,13.9,4,14.5,4.6,14.5,5.4,1,14.5,6.6,0,6.5,7.4,1,7.2,17.8,2,7.2,19.015,8.185,20,9.4,20,1,14.6,20,2,15.815,20,16.8,19.015,16.8,17.8,1,17.5,7.4,0,10.3,11,1,10.3,16,0,13.7,11,1,13.7,16", // Trash
        "0:0,10.21,5.54,1,10.48,3.13,1,13.52,3.13,1,13.79,5.54,1,15.3,6.17,1,17.2,4.65,1,19.35,6.8,1,17.83,8.7,1,18.46,10.21,1,20.87,10.48,1,20.87,13.52,1,18.46,13.79,1,17.83,15.3,1,19.35,17.2,1,17.2,19.35,1,15.3,17.83,1,13.79,18.46,1,13.52,20.87,1,10.48,20.87,1,10.21,18.46,1,8.7,17.83,1,6.8,19.35,1,4.65,17.2,1,6.17,15.3,1,5.54,13.79,1,3.13,13.52,1,3.13,10.48,1,5.54,10.21,1,6.17,8.7,1,4.65,6.8,1,6.8,4.65,1,8.7,6.17,3;7:0,14.964,12,2,14.964,13.637,13.637,14.964,12,14.964,2,10.363,14.964,9.036,13.637,9.036,12,2,9.036,10.363,10.363,9.036,12,9.036,2,13.637,9.036,14.964,10.363,14.964,12,3", // Gear
        "0:0,5.5,10,1,5.5,18.4,2,5.5,19.6,6.4,20.5,7.6,20.5,1,16.4,20.5,2,17.6,20.5,18.5,19.6,18.5,18.4,1,18.5,10;0:0,2.8,11.6,1,12,3.6,1,21.2,11.6;0:0,10,20.5,1,10,15.6,2,10,14.7,10.7,14,11.6,14,1,12.4,14,2,13.3,14,14,14.7,14,15.6,1,14,20.5", // House
        "0:0,5,21.2,1,5,3.4;0:0,5,4.4,2,8.5,2.4,11,6.4,14.5,4.4,2,16.5,3.3,18.5,3.7,19.6,4.4,1,19.6,13,2,18.5,12.3,16.5,11.9,14.5,13,2,11,15,8.5,11,5,13,3", // Flag
        "0:0,10.2,13.8,2,10.952,14.563,11.979,14.993,13.05,14.993,2,14.121,14.993,15.148,14.563,15.9,13.8,1,18.9,10.8,2,20.474,9.226,20.474,6.674,18.9,5.1,2,17.326,3.526,14.774,3.526,13.2,5.1,1,12.2,6.1,0,13.8,10.2,2,13.048,9.437,12.021,9.007,10.95,9.007,2,9.879,9.007,8.852,9.437,8.1,10.2,1,5.1,13.2,2,3.526,14.774,3.526,17.326,5.1,18.9,2,6.674,20.474,9.226,20.474,10.8,18.9,1,11.8,17.9", // Link
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,8.25,13.397,1,10.162,11.485,2,10.811,10.835,11.865,10.835,12.515,11.485,1,12.515,11.485,2,13.165,12.135,13.165,13.189,12.515,13.838,1,10.603,15.75,2,9.953,16.4,8.899,16.4,8.25,15.75,1,8.25,15.75,2,7.6,15.101,7.6,14.047,8.25,13.397,3;0:0,11.485,10.162,1,13.397,8.25,2,14.047,7.6,15.101,7.6,15.75,8.25,1,15.75,8.25,2,16.4,8.899,16.4,9.953,15.75,10.603,1,13.838,12.515,2,13.189,13.165,12.135,13.165,11.485,12.515,1,11.485,12.515,2,10.835,11.865,10.835,10.811,11.485,10.162,3", // LinkCircle
        "0:0,7.5,10.5,1,16.5,10.5,2,18.157,10.5,19.5,11.843,19.5,13.5,1,19.5,18,2,19.5,19.657,18.157,21,16.5,21,1,7.5,21,2,5.843,21,4.5,19.657,4.5,18,1,4.5,13.5,2,4.5,11.843,5.843,10.5,7.5,10.5,3;0:0,8,10.5,1,8,7.5,2,8,5.3,9.8,3.5,12,3.5,2,14.2,3.5,16,5.3,16,7.5,1,16,10.5;2:0,13.7,15.6,2,13.7,16.539,12.939,17.3,12,17.3,2,11.061,17.3,10.3,16.539,10.3,15.6,2,10.3,14.661,11.061,13.9,12,13.9,2,12.939,13.9,13.7,14.661,13.7,15.6,3", // Lock
        "0:0,7.5,10.5,1,16.5,10.5,2,18.157,10.5,19.5,11.843,19.5,13.5,1,19.5,18,2,19.5,19.657,18.157,21,16.5,21,1,7.5,21,2,5.843,21,4.5,19.657,4.5,18,1,4.5,13.5,2,4.5,11.843,5.843,10.5,7.5,10.5,3;0:0,8,10.5,1,8,7.5,2,8,5.3,9.8,3.5,12,3.5,2,13.8,3.5,15.3,4.7,15.8,6.3;2:0,13.7,15.6,2,13.7,16.539,12.939,17.3,12,17.3,2,11.061,17.3,10.3,16.539,10.3,15.6,2,10.3,14.661,11.061,13.9,12,13.9,2,12.939,13.9,13.7,14.661,13.7,15.6,3", // LockOpen
        "0:0,12,3.5,2,7.306,3.5,3.5,7.306,3.5,12,2,3.5,16.694,7.306,20.5,12,20.5,2,16.694,20.5,20.5,16.694,20.5,12,2,20.5,7.306,16.694,3.5,12,3.5,0,6.3,18,2,7.394,15.858,9.595,14.51,12,14.51,2,14.405,14.51,16.606,15.858,17.7,18;7:0,15.192,10,2,15.192,11.763,13.763,13.192,12,13.192,2,10.237,13.192,8.808,11.763,8.808,10,2,8.808,8.237,10.237,6.808,12,6.808,2,13.763,6.808,15.192,8.237,15.192,10,3", // Person
        "0:0,4,18.5,2,4.5,15,6.8,13.5,9.5,13.5,2,12.2,13.5,14.5,15,15,18.5,0,16,13.2,2,18.3,13.4,19.7,15,20,17.5,0,15.5,5.7,2,16.563,6.125,17.261,7.155,17.261,8.3,2,17.261,9.445,16.563,10.475,15.5,10.9;7:0,12.92,8.3,2,12.92,10.189,11.389,11.72,9.5,11.72,2,7.611,11.72,6.08,10.189,6.08,8.3,2,6.08,6.411,7.611,4.88,9.5,4.88,2,11.389,4.88,12.92,6.411,12.92,8.3,3", // People
        "0:0,9.4,2.4,1,14.6,2.4,2,16.257,2.4,17.6,3.743,17.6,5.4,1,17.6,18.6,2,17.6,20.257,16.257,21.6,14.6,21.6,1,9.4,21.6,2,7.743,21.6,6.4,20.257,6.4,18.6,1,6.4,5.4,2,6.4,3.743,7.743,2.4,9.4,2.4,3;0:0,10.4,18.4,1,13.6,18.4", // Phone
        "2:0,4.7,12,1,6.3,12,2,7.018,12,7.6,12.582,7.6,13.3,1,7.6,19.3,2,7.6,20.018,7.018,20.6,6.3,20.6,1,4.7,20.6,2,3.982,20.6,3.4,20.018,3.4,19.3,1,3.4,13.3,2,3.4,12.582,3.982,12,4.7,12,3;2:0,11.2,7,1,12.8,7,2,13.518,7,14.1,7.582,14.1,8.3,1,14.1,19.3,2,14.1,20.018,13.518,20.6,12.8,20.6,1,11.2,20.6,2,10.482,20.6,9.9,20.018,9.9,19.3,1,9.9,8.3,2,9.9,7.582,10.482,7,11.2,7,3;2:0,17.7,3.4,1,19.3,3.4,2,20.018,3.4,20.6,3.982,20.6,4.7,1,20.6,19.3,2,20.6,20.018,20.018,20.6,19.3,20.6,1,17.7,20.6,2,16.982,20.6,16.4,20.018,16.4,19.3,1,16.4,4.7,2,16.4,3.982,16.982,3.4,17.7,3.4,3", // Chart
        "0:0,2.8,12,2,2.8,12,6,6,12,6,2,18,6,21.2,12,21.2,12,2,21.2,12,18,18,12,18,2,6,18,2.8,12,2.8,12;7:0,15.42,12,2,15.42,13.889,13.889,15.42,12,15.42,2,10.111,15.42,8.58,13.889,8.58,12,2,8.58,10.111,10.111,8.58,12,8.58,2,13.889,8.58,15.42,10.111,15.42,12,3", // Eye
        "0:0,2.4,12,2,4.6,7.7,8,5.4,12,5.4,2,16,5.4,19.4,7.7,21.6,12,2,19.4,16.3,16,18.6,12,18.6,2,8,18.6,4.6,16.3,2.4,12,3;2:0,15.2,12,2,15.2,13.767,13.767,15.2,12,15.2,2,10.233,15.2,8.8,13.767,8.8,12,2,8.8,10.233,10.233,8.8,12,8.8,2,13.767,8.8,15.2,10.233,15.2,12,3;5:0,4.4,2.8,1,19.6,21.2;0:0,4.8,4.2,1,19.2,19.8", // EyeSlash
        "0:0,3,8,1,10,8,0,5,12,1,10,12,0,3,16,1,10,16;7:0,21.288,12,2,21.288,14.644,19.144,16.788,16.5,16.788,2,13.856,16.788,11.712,14.644,11.712,12,2,11.712,9.356,13.856,7.212,16.5,7.212,2,19.144,7.212,21.288,9.356,21.288,12,3", // MotionBlur
        "0:0,18,4.5,1,6,4.5,2,4.343,4.5,3,5.843,3,7.5,1,3,16.5,2,3,18.157,4.343,19.5,6,19.5,1,18,19.5,2,19.657,19.5,21,18.157,21,16.5,1,21,7.5,2,21,5.843,19.657,4.5,18,4.5,3;0:0,14.4,4.5,1,14.4,19.5", // SidebarRight
        "0:0,7.5,6,1,16.5,6,0,7.5,18,1,16.5,18,0,6,7.5,1,6,16.5,0,18,7.5,1,18,16.5,0,6,4.4,2,5.116,4.4,4.4,5.116,4.4,6,2,4.4,6.884,5.116,7.6,6,7.6,2,6.884,7.6,7.6,6.884,7.6,6,2,7.6,5.116,6.884,4.4,6,4.4,0,6,16.4,2,5.428,16.4,4.9,16.705,4.614,17.2,2,4.329,17.695,4.329,18.305,4.614,18.8,2,4.9,19.295,5.428,19.6,6,19.6,2,6.884,19.6,7.6,18.884,7.6,18,2,7.6,17.116,6.884,16.4,6,16.4,0,18,16.4,2,17.428,16.4,16.9,16.705,16.614,17.2,2,16.329,17.695,16.329,18.305,16.614,18.8,2,16.9,19.295,17.428,19.6,18,19.6,2,18.884,19.6,19.6,18.884,19.6,18,2,19.6,17.116,18.884,16.4,18,16.4;7:0,20.964,6,2,20.964,7.637,19.637,8.964,18,8.964,2,16.363,8.964,15.036,7.637,15.036,6,2,15.036,4.363,16.363,3.036,18,3.036,2,19.637,3.036,20.964,4.363,20.964,6,3", // FrameShape
        "0:0,12,3.8,2,13.8,3.8,14.5,5.4,15.6,6,2,16.7,6.6,18.4,6.4,19.3,7.9,2,20.2,9.5,19.2,10.9,19.2,12,2,19.2,13.1,20.2,14.5,19.3,16.1,2,18.4,17.6,16.7,17.4,15.6,18,2,14.5,18.6,13.8,20.2,12,20.2,2,10.2,20.2,9.5,18.6,8.4,18,2,7.3,17.4,5.6,17.6,4.7,16.1,2,3.8,14.5,4.8,13.1,4.8,12,2,4.8,10.9,3.8,9.5,4.7,7.9,2,5.6,6.4,7.3,6.6,8.4,6,2,9.5,5.4,10.2,3.8,12,3.8;7:0,15.192,12,2,15.192,13.763,13.763,15.192,12,15.192,2,10.237,15.192,8.808,13.763,8.808,12,2,8.808,10.237,10.237,8.808,12,8.808,2,13.763,8.808,15.192,10.237,15.192,12,3", // Flower
    )
}
