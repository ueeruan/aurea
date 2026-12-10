// GERADO por tools/icons/build_bold_icons.py. Não edite à mão: mude o script e rode de novo.

import SwiftUI

/// UI v2: os ícones encorpados do app (traço grosso, cantos redondos e meio-tom).
/// Mesma geometria do `AureaBoldIcons.kt`. `BoldGlyph.forGlyph` troca cada glifo da
/// fonte CupertinoIcons pelo desenho novo.
enum BoldGlyph: CaseIterable {
    case undo, redo, previous, next, play, pause, bookmark, bookmarkFill, copy, sidebar, close, speed, speaker, speakerMute, trimStart, split, trimEnd, moveStart, extendStart, moveEnd, extendEnd, colorFill, borderShadow, blendOpacity, mask, moveTransform, motionSculpt, editText, editPoints, editDrawing, editShape, group, camera, light, particles, material, presets, effects, cutTransition, ungroup, chevronDown, chevronUp, chevronLeft, chevronRight, chevronLeft2, arrowUp, arrowDown, arrowLeftRight, arrowUpArrowDown, swap, arrowLeftToLine, arrowRightToLine, arrowUpToLine, arrowDownToLine, arrowTurnLeftDown, arrowTurnUpRight, reset, loop, squareArrowDownRight, squareArrowLeftRight, squareArrowUpDown, squareArrowLeft, squareArrowRight, share, docExport, download, cloudDownload, triangleDown, triangleRight, fullscreen, fullscreenExit, rectExpand, exit, playCircle, pauseCircle, playRectangle, circle, circleFill, square, squareFill, rhombus, rhombusFill, diamond, diamondFill, soloOff, soloOn, star, starFill, heart, heartFill, check, checkCircle, checkCircleFill, checkSeal, checkSquare, checkSquareFill, xCircle, xCircleFill, plus, plusCircle, plusSquare, plusOnSquare, minus, minusCircle, deleteLeft, noSign, info, infoFill, question, warning, bubble, bubbleWarning, captions, viewfinder, cameraViewfinder, videocam, film, photo, photoStack, tv, musicNote, musicNotes, mic, waveform, pulse, metronome, crop, scissors, paintbrush, eyedropper, colorFilter, drop, dropFill, textFormat, squiggle, hand, bolt, snow, wrench, sliders, sliderBelowRect, timer, clock, tortoise, hare, rectStack, grid3x2, split2x2, grid, pixelGrid, dotGrid, dotHex, table, dock, lines3, ellipsis, ellipsisVertical, search, zoomIn, zoomOut, book, clipboard, docText, folder, folderPlus, trash, gear, house, flag, link, linkCircle, lock, lockOpen, person, people, phone, chart, eye, eyeSlash, motionBlur, sidebarRight

    /// O ícone novo de um glifo da fonte (os codepoints de `CupertinoGlyph`/`ShellGlyph`).
    static func forGlyph(_ c: Character) -> BoldGlyph? {
        guard let v = c.unicodeScalars.first?.value else { return nil }
        switch v {
        case 0xE000: return .motionBlur // MotionBlur
        case 0xF21C: return .reset // ArrowCounterclockwise
        case 0xF35D: return .arrowDown // ArrowDown
        case 0xF366: return .arrowUp // ArrowUp
        case 0xF36E: return .xCircleFill // XmarkCircleFill
        case 0xF37D: return .fullscreenExit // FullscreenExit
        case 0xF37E: return .editDrawing // Pencil
        case 0xF386: return .fullscreen // Fullscreen
        case 0xF3C9: return .rectStack // RectangleStack
        case 0xF3CF: return .chevronLeft // ChevronBack
        case 0xF3D2: return .chevronLeft // ChevronLeft
        case 0xF3D3: return .chevronRight // ChevronRight
        case 0xF3E7: return .book // Book
        case 0xF3E9: return .bookmark // Bookmark
        case 0xF3EA: return .bookmarkFill // BookmarkSolid
        case 0xF3F5: return .camera // Camera
        case 0xF3F6: return .camera // CameraFill
        case 0xF3FE: return .checkCircle // CheckmarkCircle
        case 0xF3FF: return .checkCircleFill // CheckmarkCircleFill
        case 0xF400: return .circleFill // CircleFill
        case 0xF401: return .circle // Circle
        case 0xF404: return .close // Xmark
        case 0xF405: return .xCircle // XmarkCircle
        case 0xF419: return .person // PersonCropCircle
        case 0xF424: return .eye // Eye
        case 0xF425: return .eye // EyeFill
        case 0xF42C: return .flag // Flag
        case 0xF434: return .folder // Folder
        case 0xF435: return .folder // FolderFill
        case 0xF43C: return .gear // Gear
        case 0xF43D: return .gear // GearAltFill
        case 0xF442: return .heart // Heart
        case 0xF443: return .heartFill // HeartFill
        case 0xF447: return .house // House
        case 0xF44C: return .info // InfoCircle
        case 0xF460: return .mic // Mic
        case 0xF461: return .mic // MicFill
        case 0xF463: return .minusCircle // MinusCircle
        case 0xF46A: return .ellipsis // Ellipsis
        case 0xF46B: return .musicNote // MusicNote
        case 0xF46C: return .musicNotes // MusicNote2
        case 0xF478: return .pause // PauseFill
        case 0xF47B: return .people // Person3
        case 0xF47C: return .people // Person3Fill
        case 0xF487: return .play // Play
        case 0xF488: return .play // PlayFill
        case 0xF489: return .plus // Plus
        case 0xF48A: return .plusCircle // AddCircled
        case 0xF4A5: return .search // Search
        case 0xF4BE: return .clock // Clock
        case 0xF4C4: return .trash // Trash
        case 0xF4C8: return .lock // Lock
        case 0xF4C9: return .lock // LockFill
        case 0xF4CA: return .share // SquareArrowUp
        case 0xF4CC: return .videocam // Videocam
        case 0xF4CD: return .videocam // VideocamFill
        case 0xF4E6: return .loop // Arrow2Squarepath
        case 0xF4EB: return .download // ArrowDownCircle
        case 0xF4EC: return .download // ArrowDownCircleFill
        case 0xF4F7: return .squareArrowDownRight // ArrowDownRightSquare
        case 0xF4FB: return .arrowDownToLine // ArrowDownToLine
        case 0xF500: return .arrowLeftRight // ArrowLeftRight
        case 0xF503: return .squareArrowLeftRight // ArrowLeftRightSquare
        case 0xF505: return .squareArrowLeft // ArrowLeftSquare
        case 0xF507: return .arrowLeftToLine // ArrowLeftToLine
        case 0xF50B: return .swap // ArrowRightArrowLeft
        case 0xF512: return .squareArrowRight // ArrowRightSquare
        case 0xF514: return .arrowRightToLine // ArrowRightToLine
        case 0xF519: return .arrowTurnLeftDown // ArrowTurnLeftDown
        case 0xF51E: return .arrowTurnUpRight // ArrowTurnUpRight
        case 0xF51F: return .arrowUpArrowDown // ArrowUpArrowDown
        case 0xF528: return .docExport // ArrowUpDoc
        case 0xF52D: return .squareArrowUpDown // ArrowUpDownSquare
        case 0xF53D: return .arrowUpToLine // ArrowUpToLine
        case 0xF544: return .undo // ArrowUturnLeft
        case 0xF549: return .redo // ArrowUturnRight
        case 0xF55D: return .triangleDown // ArrowtriangleDownFill
        case 0xF569: return .triangleRight // ArrowtriangleRightFill
        case 0xF578: return .previous // BackwardEnd
        case 0xF579: return .previous // BackwardEndAlt
        case 0xF593: return .bolt // Bolt
        case 0xF5A3: return .bubble // BubbleLeft
        case 0xF5B9: return .cameraViewfinder // CameraViewfinder
        case 0xF5BE: return .captions // CaptionsBubble
        case 0xF5BF: return .captions // CaptionsBubbleFill
        case 0xF5CB: return .checkSeal // CheckmarkSeal
        case 0xF5CF: return .checkSquare // CheckmarkSquare
        case 0xF5D0: return .checkSquareFill // CheckmarkSquareFill
        case 0xF5D5: return .chevronDown // ChevronDown
        case 0xF5DA: return .chevronLeft2 // ChevronLeft2
        case 0xF5E5: return .chevronUp // ChevronUp
        case 0xF5EC: return .dotGrid // CircleGrid3x3
        case 0xF5EE: return .dotHex // CircleGridHex
        case 0xF5F0: return .blendOpacity // CircleLefthalfFill
        case 0xF618: return .crop // Crop
        case 0xF61A: return .material // Cube
        case 0xF61B: return .material // CubeBox
        case 0xF61C: return .material // CubeBoxFill
        case 0xF61D: return .material // CubeFill
        case 0xF621: return .deleteLeft // DeleteLeft
        case 0xF632: return .clipboard // DocOnClipboard
        case 0xF634: return .copy // DocOnDoc
        case 0xF638: return .docText // DocText
        case 0xF656: return .bubbleWarning // ExclamationmarkBubble
        case 0xF660: return .warning // ExclamationmarkTriangle
        case 0xF662: return .eyeSlash // EyeSlash
        case 0xF664: return .eyedropper // Eyedropper
        case 0xF66B: return .film // Film
        case 0xF678: return .folderPlus // FolderBadgePlus
        case 0xF67F: return .next // ForwardEnd
        case 0xF680: return .next // ForwardEndAlt
        case 0xF6A5: return .grid // Grid
        case 0xF6B1: return .hand // HandRaised
        case 0xF6B9: return .hare // Hare
        case 0xF6CA: return .house // HouseFill
        case 0xF6CF: return .infoFill // InfoCircleFill
        case 0xF6DD: return .light // Lightbulb
        case 0xF6E1: return .lines3 // LineHorizontal3
        case 0xF6E5: return .link // Link
        case 0xF6E6: return .linkCircle // LinkCircle
        case 0xF6E7: return .linkCircle // LinkCircleFill
        case 0xF6FA: return .lockOpen // LockOpen
        case 0xF6FB: return .lockOpen // LockOpenFill
        case 0xF70B: return .metronome // Metronome
        case 0xF70F: return .minus // Minus
        case 0xF727: return .noSign // Nosign
        case 0xF72E: return .paintbrush // Paintbrush
        case 0xF72F: return .paintbrush // PaintbrushFill
        case 0xF736: return .pauseCircle // PauseCircle
        case 0xF73D: return .editDrawing // PencilOutline
        case 0xF767: return .photo // Photo
        case 0xF768: return .photo // PhotoFill
        case 0xF76A: return .photoStack // PhotoOnRectangle
        case 0xF76F: return .playCircle // PlayCircle
        case 0xF771: return .playRectangle // PlayRectangle
        case 0xF77E: return .plusSquare // PlusSquare
        case 0xF781: return .plusOnSquare // PlusSquareOnSquare
        case 0xF78F: return .question // QuestionCircle
        case 0xF79E: return .rectExpand // RectangleArrowUpRightArrowDownLeft
        case 0xF7A3: return .dock // RectangleDock
        case 0xF7BF: return .loop // Repeat
        case 0xF7C2: return .rhombus // Rhombus
        case 0xF7C3: return .rhombusFill // RhombusFill
        case 0xF7C9: return .scissors // Scissors
        case 0xF7CB: return .squiggle // Scribble
        case 0xF7D7: return .sidebarRight // SidebarRight
        case 0xF7DC: return .sliders // SliderHorizontal3
        case 0xF7DD: return .sliderBelowRect // SliderHorizontalBelowRectangle
        case 0xF7DF: return .soloOff // SmallcircleCircle
        case 0xF7E0: return .soloOn // SoloOn
        case 0xF7E7: return .snow // Snow
        case 0xF7E8: return .effects // Sparkles
        case 0xF7EB: return .speaker // Speaker2
        case 0xF7EE: return .speakerMute // SpeakerSlash
        case 0xF7F5: return .speed // Speedometer
        case 0xF7F8: return .square // Square
        case 0xF7FF: return .squareFill // SquareFill
        case 0xF804: return .ungroup // SquareGrid2x2
        case 0xF806: return .grid3x2 // SquareGrid3x2
        case 0xF808: return .pixelGrid // PixelGrid
        case 0xF80C: return .editShape // SquareOnCircle
        case 0xF80D: return .copy // SquareOnSquare
        case 0xF813: return .split2x2 // SquareSplit2x2
        case 0xF816: return .group // SquareStack3dDownDottedline
        case 0xF817: return .group // SquareStack3dDownRight
        case 0xF818: return .group // SquareStack3dDownRightFill
        case 0xF819: return .group // SquareStack3dUp
        case 0xF81F: return .star // Star
        case 0xF822: return .starFill // StarFill
        case 0xF831: return .diamond // SuitDiamond
        case 0xF832: return .diamondFill // SuitDiamondFill
        case 0xF844: return .table // Table
        case 0xF85C: return .textFormat // Textformat
        case 0xF860: return .textFormat // TextformatAlt
        case 0xF868: return .timer // Timer
        case 0xF86A: return .tortoise // Tortoise
        case 0xF881: return .tv // Tv
        case 0xF88D: return .viewfinder // Viewfinder
        case 0xF891: return .presets // WandRaysInverse
        case 0xF892: return .presets // WandStars
        case 0xF894: return .waveform // Waveform
        case 0xF89A: return .pulse // WaveformPathEcg
        case 0xF8A0: return .wrench // Wrench
        case 0xF8AC: return .zoomIn // ZoomIn
        case 0xF8AD: return .zoomOut // ZoomOut
        case 0xF8B7: return .chart // ChartBarAltFill
        case 0xF8C1: return .check // CheckmarkAlt
        case 0xF8C4: return .cloudDownload // CloudDownload
        case 0xF8C8: return .colorFilter // ColorFilter
        case 0xF8CF: return .phone // DevicePhonePortrait
        case 0xF8D8: return .drop // Drop
        case 0xF8D9: return .drop // DropFill
        case 0xF8DA: return .ellipsisVertical // EllipsisVertical
        case 0xF8F8: return .moveTransform // Move
        case 0xF905: return .scissors // ScissorsAlt
        case 0xF90C: return .exit // ExitBox
        default: return nil
        }
    }

    /// O ícone novo de um SF Symbol que algumas telas do iOS ainda usam.
    static func forSystemName(_ name: String) -> BoldGlyph? {
        switch name {
        case "arrow.down": return .arrowDown
        case "arrow.down.circle": return .download
        case "arrow.down.to.line": return .arrowDownToLine
        case "arrow.up": return .arrowUp
        case "camera": return .camera
        case "checkmark": return .check
        case "checkmark.circle.fill": return .checkCircleFill
        case "checkmark.seal": return .checkSeal
        case "chevron.down": return .chevronDown
        case "chevron.left": return .chevronLeft
        case "chevron.right": return .chevronRight
        case "chevron.up": return .chevronUp
        case "circle": return .circle
        case "circle.hexagongrid": return .dotHex
        case "circle.lefthalf.filled": return .blendOpacity
        case "cube.transparent": return .material
        case "diamond": return .rhombus
        case "diamond.fill": return .rhombusFill
        case "ellipsis": return .ellipsis
        case "hand.raised": return .hand
        case "heart": return .heart
        case "heart.fill": return .heartFill
        case "info.circle": return .info
        case "line.3.horizontal": return .lines3
        case "lock": return .lock
        case "lock.fill": return .lock
        case "magnifyingglass": return .search
        case "minus": return .minus
        case "minus.circle": return .minusCircle
        case "move.3d": return .moveTransform
        case "person.crop.circle": return .person
        case "person.crop.rectangle": return .person
        case "photo": return .photo
        case "photo.on.rectangle": return .photoStack
        case "play.fill": return .play
        case "plus.square": return .plusSquare
        case "scope": return .viewfinder
        case "slider.horizontal.3": return .sliders
        case "sparkles": return .effects
        case "square.3.layers.3d": return .group
        case "square.and.arrow.up": return .share
        case "square.grid.2x2": return .ungroup
        case "square.stack": return .rectStack
        case "star": return .star
        case "star.fill": return .starFill
        case "video.fill": return .videocam
        case "viewfinder": return .viewfinder
        case "wand.and.stars": return .presets
        case "xmark": return .close
        default: return nil
        }
    }
}

/// `Image(systemName:)` que, com a UI v2 ligada, desenha o ícone encorpado no lugar do
/// SF Symbol: o símbolo continua dando o tamanho (pela fonte) e a cor vem do
/// `foregroundStyle`, então nenhuma tela muda de medida.
struct AureaSymbol: View {
    let systemName: String
    @ObservedObject private var v2 = UiV2.shared
    init(systemName: String) { self.systemName = systemName }

    var body: some View {
        if v2.ligada, let glyph = BoldGlyph.forSystemName(systemName) {
            Image(systemName: systemName).hidden().overlay(
                GeometryReader { box in
                    let side = max(box.size.width, box.size.height) * 1.15
                    Canvas { context, canvas in
                        BoldIconData.draw(glyph, in: &context, rect: CGRect(origin: .zero, size: canvas), shading: .foreground)
                    }
                    .frame(width: side, height: side)
                    .position(x: box.size.width / 2, y: box.size.height / 2)
                }
            )
            .accessibilityElement(children: .ignore)
        } else {
            Image(systemName: systemName)
        }
    }
}

struct BoldIcon: View {
    let glyph: BoldGlyph
    var size: CGFloat
    var tint: Color

    var body: some View {
        Canvas { context, canvas in
            let side = min(canvas.width, canvas.height)
            BoldIconData.draw(glyph, in: &context,
                              rect: CGRect(x: (canvas.width - side) / 2, y: (canvas.height - side) / 2, width: side, height: side),
                              shading: .color(tint))
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

struct BoldPart {
    let style: Int
    let path: Path
}

enum BoldIconData {
    static let toneAlpha: Double = 0.34
    static let line = StrokeStyle(lineWidth: 2.2, lineCap: .round, lineJoin: .round)
    static let dash = StrokeStyle(lineWidth: 2.2, lineCap: .round, lineJoin: .round, dash: [2.3, 2.5])
    static let soft = StrokeStyle(lineWidth: 1.2, lineJoin: .round)
    static let dot = StrokeStyle(lineWidth: 2.2, lineCap: .round, lineJoin: .round, dash: [0.01, 3.5])

    /// Desenha o ícone na caixa `rect` (a timeline usa direto). Numa camada própria:
    /// as partes vazadas apagam só o ícone, não o que está embaixo.
    static func draw(_ glyph: BoldGlyph, in context: inout GraphicsContext, rect: CGRect, tint: Color) {
        draw(glyph, in: &context, rect: rect, shading: .color(tint))
    }

    static func draw(_ glyph: BoldGlyph, in context: inout GraphicsContext, rect: CGRect, shading: GraphicsContext.Shading) {
        let k = min(rect.width, rect.height) / 24
        context.drawLayer { layer in
            layer.translateBy(x: rect.minX, y: rect.minY)
            layer.scaleBy(x: k, y: k)
            for part in parts(glyph) {
                switch part.style {
                case 0: layer.stroke(part.path, with: shading, style: line)
                case 1: layer.stroke(part.path, with: shading, style: dash)
                case 2:
                    layer.fill(part.path, with: shading)
                    layer.stroke(part.path, with: shading, style: soft)
                case 4: layer.stroke(part.path, with: shading, style: dot)
                case 5:
                    layer.blendMode = .destinationOut
                    layer.stroke(part.path, with: .color(.black), style: line)
                    layer.blendMode = .normal
                case 6:
                    layer.blendMode = .destinationOut
                    layer.fill(part.path, with: .color(.black))
                    layer.blendMode = .normal
                default:
                    layer.drawLayer { tone in
                        tone.opacity = toneAlpha
                        tone.fill(part.path, with: shading)
                    }
                }
            }
        }
    }

    private static let cache: [BoldGlyph: [BoldPart]] = Dictionary(uniqueKeysWithValues: BoldGlyph.allCases.map { glyph in
        (glyph, raw(glyph).map { BoldPart(style: $0.0, path: decode($0.1)) })
    })

    static func parts(_ glyph: BoldGlyph) -> [BoldPart] { cache[glyph] ?? [] }

    /// 0 = M x y · 1 = L x y · 2 = C x1 y1 x2 y2 x y · 3 = Z
    private static func decode(_ o: [CGFloat]) -> Path {
        var p = Path()
        var i = 0
        while i < o.count {
            switch Int(o[i]) {
            case 0: p.move(to: CGPoint(x: o[i + 1], y: o[i + 2])); i += 3
            case 1: p.addLine(to: CGPoint(x: o[i + 1], y: o[i + 2])); i += 3
            case 2:
                p.addCurve(to: CGPoint(x: o[i + 5], y: o[i + 6]),
                           control1: CGPoint(x: o[i + 1], y: o[i + 2]), control2: CGPoint(x: o[i + 3], y: o[i + 4]))
                i += 7
            default: p.closeSubpath(); i += 1
            }
        }
        return p
    }

    private static func raw(_ glyph: BoldGlyph) -> [(Int, [CGFloat])] {
        let index = BoldGlyph.allCases.firstIndex(of: glyph) ?? 0
        return packed[index].split(separator: ";").map { part in
            let pieces = part.split(separator: ":")
            return (Int(pieces[0]) ?? 0, pieces[1].split(separator: ",").map { CGFloat(Double($0) ?? 0) })
        }
    }

    /// Um texto por ícone, na ordem do `BoldGlyph`: partes 'estilo:números' separadas por ';'.
    private static let packed: [String] = [
        "0:0,8.6,3.4,1,4,8,1,8.6,12.6;0:0,4.6,8,1,14,8,2,17.3,8,20,10.7,20,14,2,20,17.3,17.3,20,14,20,1,9.5,20", // Undo
        "0:0,15.4,3.4,1,20,8,1,15.4,12.6;0:0,19.4,8,1,10,8,2,6.7,8,4,10.7,4,14,2,4,17.3,6.7,20,10,20,1,14.5,20", // Redo
        "2:0,5.2,4.6,1,5.6,4.6,2,6.373,4.6,7,5.227,7,6,1,7,18,2,7,18.773,6.373,19.4,5.6,19.4,1,5.2,19.4,2,4.427,19.4,3.8,18.773,3.8,18,1,3.8,6,2,3.8,5.227,4.427,4.6,5.2,4.6,3;2:0,19.6,5.4,1,9.6,12,1,19.6,18.6,3", // Previous
        "2:0,18.8,4.6,1,18.4,4.6,2,17.627,4.6,17,5.227,17,6,1,17,18,2,17,18.773,17.627,19.4,18.4,19.4,1,18.8,19.4,2,19.573,19.4,20.2,18.773,20.2,18,1,20.2,6,2,20.2,5.227,19.573,4.6,18.8,4.6,3;2:0,4.4,5.4,1,14.4,12,1,4.4,18.6,3", // Next
        "2:0,7.2,4.8,1,19.6,12,1,7.2,19.2,3", // Play
        "2:0,7.5,4.6,1,8.5,4.6,2,9.439,4.6,10.2,5.361,10.2,6.3,1,10.2,17.7,2,10.2,18.639,9.439,19.4,8.5,19.4,1,7.5,19.4,2,6.561,19.4,5.8,18.639,5.8,17.7,1,5.8,6.3,2,5.8,5.361,6.561,4.6,7.5,4.6,3;2:0,15.5,4.6,1,16.5,4.6,2,17.439,4.6,18.2,5.361,18.2,6.3,1,18.2,17.7,2,18.2,18.639,17.439,19.4,16.5,19.4,1,15.5,19.4,2,14.561,19.4,13.8,18.639,13.8,17.7,1,13.8,6.3,2,13.8,5.361,14.561,4.6,15.5,4.6,3", // Pause
        "3:0,6,5.6,2,6,4.4,6.9,3.5,8.1,3.5,1,15.9,3.5,2,17.1,3.5,18,4.4,18,5.6,1,18,20.4,1,12,16.2,1,6,20.4,3;0:0,6,5.6,2,6,4.4,6.9,3.5,8.1,3.5,1,15.9,3.5,2,17.1,3.5,18,4.4,18,5.6,1,18,20.4,1,12,16.2,1,6,20.4,3", // Bookmark
        "2:0,6,5.6,2,6,4.4,6.9,3.5,8.1,3.5,1,15.9,3.5,2,17.1,3.5,18,4.4,18,5.6,1,18,20.4,1,12,16.2,1,6,20.4,3", // BookmarkFill
        "0:0,3.6,13.4,1,3.6,6.2,2,3.6,4.76,4.76,3.6,6.2,3.6,1,13.4,3.6;3:0,11.2,8.6,1,18,8.6,2,19.436,8.6,20.6,9.764,20.6,11.2,1,20.6,18,2,20.6,19.436,19.436,20.6,18,20.6,1,11.2,20.6,2,9.764,20.6,8.6,19.436,8.6,18,1,8.6,11.2,2,8.6,9.764,9.764,8.6,11.2,8.6,3;0:0,11.2,8.6,1,18,8.6,2,19.436,8.6,20.6,9.764,20.6,11.2,1,20.6,18,2,20.6,19.436,19.436,20.6,18,20.6,1,11.2,20.6,2,9.764,20.6,8.6,19.436,8.6,18,1,8.6,11.2,2,8.6,9.764,9.764,8.6,11.2,8.6,3", // Copy
        "3:0,9.6,4.5,1,6,4.5,2,4.34,4.5,3,5.84,3,7.5,1,3,16.5,2,3,18.16,4.34,19.5,6,19.5,1,9.6,19.5,3;0:0,6,4.5,1,18,4.5,2,19.657,4.5,21,5.843,21,7.5,1,21,16.5,2,21,18.157,19.657,19.5,18,19.5,1,6,19.5,2,4.343,19.5,3,18.157,3,16.5,1,3,7.5,2,3,5.843,4.343,4.5,6,4.5,3;0:0,9.6,4.5,1,9.6,19.5", // Sidebar
        "0:0,6.2,6.2,1,17.8,17.8;0:0,17.8,6.2,1,6.2,17.8", // Close
        "3:0,4.552,18.5,2,2.465,14.886,3.275,10.295,6.472,7.612,2,9.669,4.929,14.331,4.929,17.528,7.612,2,20.725,10.295,21.535,14.886,19.448,18.5,3;0:0,4.552,18.5,2,2.465,14.886,3.275,10.295,6.472,7.612,2,9.669,4.929,14.331,4.929,17.528,7.612,2,20.725,10.295,21.535,14.886,19.448,18.5;0:0,12,14.2,1,16.4,9.2;2:0,14.1,14.2,2,14.1,15.36,13.16,16.3,12,16.3,2,10.84,16.3,9.9,15.36,9.9,14.2,2,9.9,13.04,10.84,12.1,12,12.1,2,13.16,12.1,14.1,13.04,14.1,14.2,3", // Speed
        "2:0,3.8,9.4,2,3.8,8.6,4.4,8,5.2,8,1,7.9,8,1,12.1,4.5,2,12.8,3.9,13.8,4.4,13.8,5.3,1,13.8,18.7,2,13.8,19.6,12.8,20.1,12.1,19.5,1,7.9,16,1,5.2,16,2,4.4,16,3.8,15.4,3.8,14.6,3;0:0,16.209,9.325,2,16.967,10.007,17.4,10.98,17.4,12,2,17.4,13.02,16.967,13.993,16.209,14.675;0:0,18.428,6.484,2,20.058,7.853,21,9.872,21,12,2,21,14.128,20.058,16.147,18.428,17.516", // Speaker
        "2:0,3.8,9.4,2,3.8,8.6,4.4,8,5.2,8,1,7.9,8,1,12.1,4.5,2,12.8,3.9,13.8,4.4,13.8,5.3,1,13.8,18.7,2,13.8,19.6,12.8,20.1,12.1,19.5,1,7.9,16,1,5.2,16,2,4.4,16,3.8,15.4,3.8,14.6,3;0:0,16.6,9.4,1,21.2,14.6;0:0,21.2,9.4,1,16.6,14.6", // SpeakerMute
        "1:0,4.4,7.5,1,7.2,7.5,2,8.305,7.5,9.2,8.395,9.2,9.5,1,9.2,14.5,2,9.2,15.605,8.305,16.5,7.2,16.5,1,4.4,16.5,2,3.295,16.5,2.4,15.605,2.4,14.5,1,2.4,9.5,2,2.4,8.395,3.295,7.5,4.4,7.5,3;2:0,16.8,7.6,1,19.6,7.6,2,20.705,7.6,21.6,8.495,21.6,9.6,1,21.6,14.4,2,21.6,15.505,20.705,16.4,19.6,16.4,1,16.8,16.4,2,15.695,16.4,14.8,15.505,14.8,14.4,1,14.8,9.6,2,14.8,8.495,15.695,7.6,16.8,7.6,3;0:0,12,4.6,1,12,21;2:0,9.6,2.6,1,14.4,2.6,1,12,5.4,3", // TrimStart
        "2:0,4.4,7.6,1,7.2,7.6,2,8.305,7.6,9.2,8.495,9.2,9.6,1,9.2,14.4,2,9.2,15.505,8.305,16.4,7.2,16.4,1,4.4,16.4,2,3.295,16.4,2.4,15.505,2.4,14.4,1,2.4,9.6,2,2.4,8.495,3.295,7.6,4.4,7.6,3;2:0,16.8,7.6,1,19.6,7.6,2,20.705,7.6,21.6,8.495,21.6,9.6,1,21.6,14.4,2,21.6,15.505,20.705,16.4,19.6,16.4,1,16.8,16.4,2,15.695,16.4,14.8,15.505,14.8,14.4,1,14.8,9.6,2,14.8,8.495,15.695,7.6,16.8,7.6,3;0:0,12,4.6,1,12,21;2:0,9.6,2.6,1,14.4,2.6,1,12,5.4,3", // Split
        "1:0,19.6,7.5,1,16.8,7.5,2,15.695,7.5,14.8,8.395,14.8,9.5,1,14.8,14.5,2,14.8,15.605,15.695,16.5,16.8,16.5,1,19.6,16.5,2,20.705,16.5,21.6,15.605,21.6,14.5,1,21.6,9.5,2,21.6,8.395,20.705,7.5,19.6,7.5,3;2:0,7.2,7.6,1,4.4,7.6,2,3.295,7.6,2.4,8.495,2.4,9.6,1,2.4,14.4,2,2.4,15.505,3.295,16.4,4.4,16.4,1,7.2,16.4,2,8.305,16.4,9.2,15.505,9.2,14.4,1,9.2,9.6,2,9.2,8.495,8.305,7.6,7.2,7.6,3;0:0,12,4.6,1,12,21;2:0,14.4,2.6,1,9.6,2.6,1,12,5.4,3", // TrimEnd
        "0:0,3.4,4.6,1,3.4,21;2:0,1,2.6,1,5.8,2.6,1,3.4,5.4,3;2:0,14.6,7.6,1,19.6,7.6,2,20.705,7.6,21.6,8.495,21.6,9.6,1,21.6,14.4,2,21.6,15.505,20.705,16.4,19.6,16.4,1,14.6,16.4,2,13.495,16.4,12.6,15.505,12.6,14.4,1,12.6,9.6,2,12.6,8.495,13.495,7.6,14.6,7.6,3;0:0,10.4,12,1,6.4,12;0:0,8.7,9.6,1,6.3,12,1,8.7,14.4", // MoveStart
        "0:0,3.4,4.6,1,3.4,21;2:0,1,2.6,1,5.8,2.6,1,3.4,5.4,3;2:0,14.6,7.6,1,19.6,7.6,2,20.705,7.6,21.6,8.495,21.6,9.6,1,21.6,14.4,2,21.6,15.505,20.705,16.4,19.6,16.4,1,14.6,16.4,2,13.495,16.4,12.6,15.505,12.6,14.4,1,12.6,9.6,2,12.6,8.495,13.495,7.6,14.6,7.6,3;1:0,12.6,7.5,1,8,7.5,2,6.9,7.5,6,8.4,6,9.5,1,6,14.5,2,6,15.6,6.9,16.5,8,16.5,1,12.6,16.5", // ExtendStart
        "0:0,20.6,4.6,1,20.6,21;2:0,23,2.6,1,18.2,2.6,1,20.6,5.4,3;2:0,9.4,7.6,1,4.4,7.6,2,3.295,7.6,2.4,8.495,2.4,9.6,1,2.4,14.4,2,2.4,15.505,3.295,16.4,4.4,16.4,1,9.4,16.4,2,10.505,16.4,11.4,15.505,11.4,14.4,1,11.4,9.6,2,11.4,8.495,10.505,7.6,9.4,7.6,3;0:0,13.6,12,1,17.6,12;0:0,15.3,9.6,1,17.7,12,1,15.3,14.4", // MoveEnd
        "0:0,20.6,4.6,1,20.6,21;2:0,23,2.6,1,18.2,2.6,1,20.6,5.4,3;2:0,9.4,7.6,1,4.4,7.6,2,3.295,7.6,2.4,8.495,2.4,9.6,1,2.4,14.4,2,2.4,15.505,3.295,16.4,4.4,16.4,1,9.4,16.4,2,10.505,16.4,11.4,15.505,11.4,14.4,1,11.4,9.6,2,11.4,8.495,10.505,7.6,9.4,7.6,3;1:0,11.4,7.5,1,16,7.5,2,17.1,7.5,18,8.4,18,9.5,1,18,14.5,2,18,15.6,17.1,16.5,16,16.5,1,11.4,16.5", // ExtendEnd
        "3:0,3.2,11.4,1,18,11.4,1,10.6,18.8,3;0:0,3.2,11.4,1,10.6,4,1,18,11.4,1,10.6,18.8,3;2:0,20.3,13,2,20.3,13,22.5,15.9,22.5,17.4,2,22.5,18.6,21.5,19.6,20.3,19.6,2,19.1,19.6,18.1,18.6,18.1,17.4,2,18.1,15.9,20.3,13,20.3,13,3", // ColorFill
        "3:0,16,8.2,1,18,8.2,2,19.38,8.2,20.5,9.32,20.5,10.7,1,20.5,18,2,20.5,19.38,19.38,20.5,18,20.5,1,10.7,20.5,2,9.32,20.5,8.2,19.38,8.2,18,1,8.2,16,1,13,16,2,14.66,16,16,14.66,16,13,3;3:0,16,8.2,1,18,8.2,2,19.38,8.2,20.5,9.32,20.5,10.7,1,20.5,18,2,20.5,19.38,19.38,20.5,18,20.5,1,10.7,20.5,2,9.32,20.5,8.2,19.38,8.2,18,1,8.2,16,1,13,16,2,14.66,16,16,14.66,16,13,3;0:0,6.5,3.5,1,13,3.5,2,14.657,3.5,16,4.843,16,6.5,1,16,13,2,16,14.657,14.657,16,13,16,1,6.5,16,2,4.843,16,3.5,14.657,3.5,13,1,3.5,6.5,2,3.5,4.843,4.843,3.5,6.5,3.5,3", // BorderShadow
        "2:0,12,20.6,2,7.25,20.6,3.4,16.75,3.4,12,2,3.4,7.25,7.25,3.4,12,3.4,3;3:0,12,3.4,2,16.75,3.4,20.6,7.25,20.6,12,2,20.6,16.75,16.75,20.6,12,20.6,3;0:0,20.6,12,2,20.6,16.75,16.75,20.6,12,20.6,2,7.25,20.6,3.4,16.75,3.4,12,2,3.4,7.25,7.25,3.4,12,3.4,2,16.75,3.4,20.6,7.25,20.6,12,3", // BlendOpacity
        "3:0,7.7,3.5,1,16.3,3.5,2,18.62,3.5,20.5,5.38,20.5,7.7,1,20.5,16.3,2,20.5,18.62,18.62,20.5,16.3,20.5,1,7.7,20.5,2,5.38,20.5,3.5,18.62,3.5,16.3,1,3.5,7.7,2,3.5,5.38,5.38,3.5,7.7,3.5,3;0:0,7.7,3.5,1,16.3,3.5,2,18.62,3.5,20.5,5.38,20.5,7.7,1,20.5,16.3,2,20.5,18.62,18.62,20.5,16.3,20.5,1,7.7,20.5,2,5.38,20.5,3.5,18.62,3.5,16.3,1,3.5,7.7,2,3.5,5.38,5.38,3.5,7.7,3.5,3;2:0,16.4,12,2,16.4,14.43,14.43,16.4,12,16.4,2,9.57,16.4,7.6,14.43,7.6,12,2,7.6,9.57,9.57,7.6,12,7.6,2,14.43,7.6,16.4,9.57,16.4,12,3", // Mask
        "0:0,12,5,1,12,19;0:0,5,12,1,19,12;2:0,12,2,1,15,5.6,1,9,5.6,3;2:0,12,22,1,9,18.4,1,15,18.4,3;2:0,2,12,1,5.6,9,1,5.6,15,3;2:0,22,12,1,18.4,15,1,18.4,9,3;3:0,15.4,12,2,15.4,13.878,13.878,15.4,12,15.4,2,10.122,15.4,8.6,13.878,8.6,12,2,8.6,10.122,10.122,8.6,12,8.6,2,13.878,8.6,15.4,10.122,15.4,12,3", // MoveTransform
        "4:0,3.4,20.4,2,8.6,20.4,8.4,12.6,12.6,10.8;3:0,22.4,7.6,2,22.4,10.582,19.982,13,17,13,2,14.018,13,11.6,10.582,11.6,7.6,2,11.6,4.618,14.018,2.2,17,2.2,2,19.982,2.2,22.4,4.618,22.4,7.6,3;2:0,20.4,7.6,2,20.4,9.478,18.878,11,17,11,2,15.122,11,13.6,9.478,13.6,7.6,2,13.6,5.722,15.122,4.2,17,4.2,2,18.878,4.2,20.4,5.722,20.4,7.6,3", // MotionSculpt
        "0:0,3.8,7.2,1,3.8,5,1,15.6,5,1,15.6,7.2;0:0,9.7,5,1,9.7,19.4;0:0,7.4,19.4,1,12,19.4;0:0,19.6,6.4,1,19.6,19.6;0:0,17.6,5,2,18.7,5,19.6,5.6,19.6,6.4,2,19.6,5.6,20.5,5,21.6,5;0:0,17.6,21,2,18.7,21,19.6,20.4,19.6,19.6,2,19.6,20.4,20.5,21,21.6,21", // EditText
        "0:0,4.5,18.5,2,9,5,15,19,19.5,5.5;0:0,12,12,1,16.6,9.2;2:0,3.4,16.3,1,5.6,16.3,2,6.208,16.3,6.7,16.792,6.7,17.4,1,6.7,19.6,2,6.7,20.208,6.208,20.7,5.6,20.7,1,3.4,20.7,2,2.792,20.7,2.3,20.208,2.3,19.6,1,2.3,17.4,2,2.3,16.792,2.792,16.3,3.4,16.3,3;2:0,18.4,3.3,1,20.6,3.3,2,21.208,3.3,21.7,3.792,21.7,4.4,1,21.7,6.6,2,21.7,7.208,21.208,7.7,20.6,7.7,1,18.4,7.7,2,17.792,7.7,17.3,7.208,17.3,6.6,1,17.3,4.4,2,17.3,3.792,17.792,3.3,18.4,3.3,3;2:0,14.2,12,2,14.2,13.215,13.215,14.2,12,14.2,2,10.785,14.2,9.8,13.215,9.8,12,2,9.8,10.785,10.785,9.8,12,9.8,2,13.215,9.8,14.2,10.785,14.2,12,3;2:0,18.5,8.8,2,18.5,9.518,17.918,10.1,17.2,10.1,2,16.482,10.1,15.9,9.518,15.9,8.8,2,15.9,8.082,16.482,7.5,17.2,7.5,2,17.918,7.5,18.5,8.082,18.5,8.8,3", // EditPoints
        "3:0,14.8,4.4,1,19.6,9.2,1,9.2,19.6,1,3.6,20.4,1,4.4,14.8,3;0:0,14.8,4.4,1,19.6,9.2,1,9.2,19.6,1,3.6,20.4,1,4.4,14.8,3;0:0,12.8,6.4,1,17.6,11.2", // EditDrawing
        "3:0,20.8,15.4,2,20.8,18.382,18.382,20.8,15.4,20.8,2,12.418,20.8,10,18.382,10,15.4,2,10,12.418,12.418,10,15.4,10,2,18.382,10,20.8,12.418,20.8,15.4,3;0:0,20.8,15.4,2,20.8,18.382,18.382,20.8,15.4,20.8,2,12.418,20.8,10,18.382,10,15.4,2,10,12.418,12.418,10,15.4,10,2,18.382,10,20.8,12.418,20.8,15.4,3;0:0,5.8,3.4,1,11.6,3.4,2,12.925,3.4,14,4.475,14,5.8,1,14,11.6,2,14,12.925,12.925,14,11.6,14,1,5.8,14,2,4.475,14,3.4,12.925,3.4,11.6,1,3.4,5.8,2,3.4,4.475,4.475,3.4,5.8,3.4,3", // EditShape
        "3:0,12,3.4,1,20.6,8,1,12,12.6,1,3.4,8,3;0:0,12,3.4,1,20.6,8,1,12,12.6,1,3.4,8,3;0:0,3.4,12.2,1,12,16.8,1,20.6,12.2;0:0,3.4,16.2,1,12,20.8,1,20.6,16.2", // Group
        "0:0,5.5,6.6,1,18.5,6.6,2,20.157,6.6,21.5,7.943,21.5,9.6,1,21.5,17,2,21.5,18.657,20.157,20,18.5,20,1,5.5,20,2,3.843,20,2.5,18.657,2.5,17,1,2.5,9.6,2,2.5,7.943,3.843,6.6,5.5,6.6,3;0:0,8,6.6,1,9.3,4.4,1,14.7,4.4,1,16,6.6;3:0,16,13.3,2,16,15.509,14.209,17.3,12,17.3,2,9.791,17.3,8,15.509,8,13.3,2,8,11.091,9.791,9.3,12,9.3,2,14.209,9.3,16,11.091,16,13.3,3;0:0,16,13.3,2,16,15.509,14.209,17.3,12,17.3,2,9.791,17.3,8,15.509,8,13.3,2,8,11.091,9.791,9.3,12,9.3,2,14.209,9.3,16,11.091,16,13.3,3;2:0,19.2,9.6,2,19.2,10.208,18.708,10.7,18.1,10.7,2,17.492,10.7,17,10.208,17,9.6,2,17,8.992,17.492,8.5,18.1,8.5,2,18.708,8.5,19.2,8.992,19.2,9.6,3", // Camera
        "3:0,7.475,13.925,2,4.975,11.426,4.975,7.374,7.475,4.875,2,9.974,2.375,14.026,2.375,16.525,4.875,2,19.025,7.374,19.025,11.426,16.525,13.925,1,14.8,16.6,1,9.2,16.6,3;0:0,7.475,13.925,2,4.975,11.426,4.975,7.374,7.475,4.875,2,9.974,2.375,14.026,2.375,16.525,4.875,2,19.025,7.374,19.025,11.426,16.525,13.925,1,14.8,16.6,1,9.2,16.6,3;0:0,9.4,19.3,1,14.6,19.3;0:0,10.4,21.6,1,13.6,21.6", // Light
        "2:0,12.4,7.4,2,12.848,9.752,14.248,11.152,16.6,11.6,2,14.248,12.048,12.848,13.448,12.4,15.8,2,11.952,13.448,10.552,12.048,8.2,11.6,2,10.552,11.152,11.952,9.752,12.4,7.4,3;2:0,7.8,6.4,2,7.8,7.615,6.815,8.6,5.6,8.6,2,4.385,8.6,3.4,7.615,3.4,6.4,2,3.4,5.185,4.385,4.2,5.6,4.2,2,6.815,4.2,7.8,5.185,7.8,6.4,3;2:0,20.1,5.2,2,20.1,6.028,19.428,6.7,18.6,6.7,2,17.772,6.7,17.1,6.028,17.1,5.2,2,17.1,4.372,17.772,3.7,18.6,3.7,2,19.428,3.7,20.1,4.372,20.1,5.2,3;2:0,21.4,16.6,2,21.4,17.925,20.325,19,19,19,2,17.675,19,16.6,17.925,16.6,16.6,2,16.6,15.275,17.675,14.2,19,14.2,2,20.325,14.2,21.4,15.275,21.4,16.6,3;2:0,9.2,18.4,2,9.2,19.284,8.484,20,7.6,20,2,6.716,20,6,19.284,6,18.4,2,6,17.516,6.716,16.8,7.6,16.8,2,8.484,16.8,9.2,17.516,9.2,18.4,3;2:0,4.9,13,2,4.9,13.608,4.408,14.1,3.8,14.1,2,3.192,14.1,2.7,13.608,2.7,13,2,2.7,12.392,3.192,11.9,3.8,11.9,2,4.408,11.9,4.9,12.392,4.9,13,3", // Particles
        "3:0,12,2.8,1,20.2,7.4,1,12,12,1,3.8,7.4,3;0:0,12,2.8,1,20.2,7.4,1,20.2,16.6,1,12,21.2,1,3.8,16.6,1,3.8,7.4,3;0:0,3.8,7.4,1,12,12,1,20.2,7.4;0:0,12,12,1,12,21.2", // Material
        "0:0,3.8,20.2,1,13,11;2:0,16.6,2.8,2,17.091,5.376,18.624,6.909,21.2,7.4,2,18.624,7.891,17.091,9.424,16.6,12,2,16.109,9.424,14.576,7.891,12,7.4,2,14.576,6.909,16.109,5.376,16.6,2.8,3;2:0,7.6,2.3,2,7.845,3.588,8.612,4.355,9.9,4.6,2,8.612,4.845,7.845,5.612,7.6,6.9,2,7.355,5.612,6.588,4.845,5.3,4.6,2,6.588,4.355,7.355,3.588,7.6,2.3,3;2:0,20.2,13.4,2,20.413,14.52,21.08,15.187,22.2,15.4,2,21.08,15.613,20.413,16.28,20.2,17.4,2,19.987,16.28,19.32,15.613,18.2,15.4,2,19.32,15.187,19.987,14.52,20.2,13.4,3", // Presets
        "3:0,9.8,5.6,2,10.813,9.653,13.347,12.187,17.4,13.2,2,13.347,14.213,10.813,16.747,9.8,20.8,2,8.787,16.747,6.253,14.213,2.2,13.2,2,6.253,12.187,8.787,9.653,9.8,5.6,3;0:0,9.8,5.6,2,10.813,9.653,13.347,12.187,17.4,13.2,2,13.347,14.213,10.813,16.747,9.8,20.8,2,8.787,16.747,6.253,14.213,2.2,13.2,2,6.253,12.187,8.787,9.653,9.8,5.6,3;2:0,18.4,2,2,18.784,4.016,19.984,5.216,22,5.6,2,19.984,5.984,18.784,7.184,18.4,9.2,2,18.016,7.184,16.816,5.984,14.8,5.6,2,16.816,5.216,18.016,4.016,18.4,2,3;2:0,19,15.1,2,19.245,16.388,20.012,17.155,21.3,17.4,2,20.012,17.645,19.245,18.412,19,19.7,2,18.755,18.412,17.988,17.645,16.7,17.4,2,17.988,17.155,18.755,16.388,19,15.1,3", // Effects
        "3:0,10.2,19,1,6,19,2,4.34,19,3,17.66,3,16,1,3,8,2,3,6.34,4.34,5,6,5,1,13.8,5,3;0:0,6,5,1,18,5,2,19.657,5,21,6.343,21,8,1,21,16,2,21,17.657,19.657,19,18,19,1,6,19,2,4.343,19,3,17.657,3,16,1,3,8,2,3,6.343,4.343,5,6,5,3;0:0,13.8,5,1,10.2,19", // CutTransition
        "3:0,5.2,3.2,1,8.8,3.2,2,9.905,3.2,10.8,4.095,10.8,5.2,1,10.8,8.8,2,10.8,9.905,9.905,10.8,8.8,10.8,1,5.2,10.8,2,4.095,10.8,3.2,9.905,3.2,8.8,1,3.2,5.2,2,3.2,4.095,4.095,3.2,5.2,3.2,3;0:0,5.2,3.2,1,8.8,3.2,2,9.905,3.2,10.8,4.095,10.8,5.2,1,10.8,8.8,2,10.8,9.905,9.905,10.8,8.8,10.8,1,5.2,10.8,2,4.095,10.8,3.2,9.905,3.2,8.8,1,3.2,5.2,2,3.2,4.095,4.095,3.2,5.2,3.2,3;0:0,15.2,3.2,1,18.8,3.2,2,19.905,3.2,20.8,4.095,20.8,5.2,1,20.8,8.8,2,20.8,9.905,19.905,10.8,18.8,10.8,1,15.2,10.8,2,14.095,10.8,13.2,9.905,13.2,8.8,1,13.2,5.2,2,13.2,4.095,14.095,3.2,15.2,3.2,3;0:0,5.2,13.2,1,8.8,13.2,2,9.905,13.2,10.8,14.095,10.8,15.2,1,10.8,18.8,2,10.8,19.905,9.905,20.8,8.8,20.8,1,5.2,20.8,2,4.095,20.8,3.2,19.905,3.2,18.8,1,3.2,15.2,2,3.2,14.095,4.095,13.2,5.2,13.2,3;0:0,15.2,13.2,1,18.8,13.2,2,19.905,13.2,20.8,14.095,20.8,15.2,1,20.8,18.8,2,20.8,19.905,19.905,20.8,18.8,20.8,1,15.2,20.8,2,14.095,20.8,13.2,19.905,13.2,18.8,1,13.2,15.2,2,13.2,14.095,14.095,13.2,15.2,13.2,3", // Ungroup
        "0:0,6,9,1,12,15,1,18,9", // ChevronDown
        "0:0,6,15,1,12,9,1,18,15", // ChevronUp
        "0:0,15,5.5,1,8.5,12,1,15,18.5", // ChevronLeft
        "0:0,9,5.5,1,15.5,12,1,9,18.5", // ChevronRight
        "0:0,12.2,6,1,6.2,12,1,12.2,18;0:0,18.6,6,1,12.6,12,1,18.6,18", // ChevronLeft2
        "0:0,12,20,1,12,4.5;0:0,15.535,8.035,1,12,4.5,1,8.465,8.035", // ArrowUp
        "0:0,12,4,1,12,19.5;0:0,8.465,15.965,1,12,19.5,1,15.535,15.965", // ArrowDown
        "0:0,4,12,1,20,12;0:0,6.828,9.172,1,4,12,1,6.828,14.828;0:0,17.172,14.828,1,20,12,1,17.172,9.172", // ArrowLeftRight
        "0:0,8,19.5,1,8,4.5;0:0,10.687,7.187,1,8,4.5,1,5.313,7.187;0:0,16,4.5,1,16,19.5;0:0,13.313,16.813,1,16,19.5,1,18.687,16.813", // ArrowUpArrowDown
        "0:0,4,8,1,20,8;0:0,17.313,10.687,1,20,8,1,17.313,5.313;0:0,20,16,1,4,16;0:0,6.687,13.313,1,4,16,1,6.687,18.687", // Swap
        "0:0,4.2,5,1,4.2,19;0:0,20,12,1,8.5,12;0:0,11.611,8.889,1,8.5,12,1,11.611,15.111", // ArrowLeftToLine
        "0:0,19.8,5,1,19.8,19;0:0,4,12,1,15.5,12;0:0,12.389,8.889,1,15.5,12,1,12.389,15.111", // ArrowRightToLine
        "0:0,19,4.2,1,5,4.2;0:0,12,20,1,12,8.5;0:0,15.111,11.611,1,12,8.5,1,8.889,11.611", // ArrowUpToLine
        "0:0,5,19.8,1,19,19.8;0:0,12,4,1,12,15.5;0:0,8.889,12.389,1,12,15.5,1,15.111,12.389", // ArrowDownToLine
        "0:0,19.5,6,1,11,6,2,8.8,6,7,7.8,7,10,1,7,19;0:0,4.172,16.172,1,7,19,1,9.828,16.172", // ArrowTurnLeftDown
        "0:0,5,19.5,1,5,12,2,5,9.8,6.8,8,9,8,1,19,8;0:0,16.172,10.828,1,19,8,1,16.172,5.172", // ArrowTurnUpRight
        "0:0,5.447,7.811,2,7.449,4.951,11.076,3.72,14.406,4.77,2,17.736,5.82,20,8.908,20,12.4,2,20,15.892,17.736,18.98,14.406,20.03,2,11.076,21.08,7.449,19.849,5.447,16.989;0:0,4.739,3.875,1,5.447,7.811,1,9.384,7.103", // Reset
        "0:0,4.5,11.5,1,4.5,9.5,2,4.5,7.6,6.1,6,8,6,1,19,6;0:0,16.313,8.687,1,19,6,1,16.313,3.313;0:0,19.5,12.5,1,19.5,14.5,2,19.5,16.4,17.9,18,16,18,1,5,18;0:0,7.687,15.313,1,5,18,1,7.687,20.687", // Loop
        "3:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,8.4,8.4,1,15.6,15.6;0:0,11.4,15.6,1,15.6,15.6,1,15.6,11.4", // SquareArrowDownRight
        "3:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.6,12,1,16.4,12;0:0,9.721,9.879,1,7.6,12,1,9.721,14.121;0:0,14.279,14.121,1,16.4,12,1,14.279,9.879", // SquareArrowLeftRight
        "3:0,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,3;0:0,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,3;0:0,12,7.6,1,12,16.4;0:0,14.121,9.721,1,12,7.6,1,9.879,9.721;0:0,9.879,14.279,1,12,16.4,1,14.121,14.279", // SquareArrowUpDown
        "3:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,16.5,12,1,7.8,12;0:0,10.346,9.454,1,7.8,12,1,10.346,14.546", // SquareArrowLeft
        "3:0,16.5,3.5,1,7.5,3.5,2,5.291,3.5,3.5,5.291,3.5,7.5,1,3.5,16.5,2,3.5,18.709,5.291,20.5,7.5,20.5,1,16.5,20.5,2,18.709,20.5,20.5,18.709,20.5,16.5,1,20.5,7.5,2,20.5,5.291,18.709,3.5,16.5,3.5,3;0:0,16.5,3.5,1,7.5,3.5,2,5.291,3.5,3.5,5.291,3.5,7.5,1,3.5,16.5,2,3.5,18.709,5.291,20.5,7.5,20.5,1,16.5,20.5,2,18.709,20.5,20.5,18.709,20.5,16.5,1,20.5,7.5,2,20.5,5.291,18.709,3.5,16.5,3.5,3;0:0,7.5,12,1,16.2,12;0:0,13.654,9.454,1,16.2,12,1,13.654,14.546", // SquareArrowRight
        "3:0,7.3,9.5,1,16.7,9.5,2,18.246,9.5,19.5,10.754,19.5,12.3,1,19.5,18.2,2,19.5,19.746,18.246,21,16.7,21,1,7.3,21,2,5.754,21,4.5,19.746,4.5,18.2,1,4.5,12.3,2,4.5,10.754,5.754,9.5,7.3,9.5,3;0:0,8.2,9.5,1,7.3,9.5,2,5.75,9.5,4.5,10.75,4.5,12.3,1,4.5,18.2,2,4.5,19.75,5.75,21,7.3,21,1,16.7,21,2,18.25,21,19.5,19.75,19.5,18.2,1,19.5,12.3,2,19.5,10.75,18.25,9.5,16.7,9.5,1,15.8,9.5;0:0,12,15,1,12,2.8;0:0,14.687,5.487,1,12,2.8,1,9.313,5.487", // Share
        "3:0,7.5,2.8,1,13.8,2.8,1,18.8,7.8,1,18.8,19.2,2,18.8,20.3,17.9,21.2,16.8,21.2,1,7.5,21.2,2,6.4,21.2,5.5,20.3,5.5,19.2,1,5.5,4.8,2,5.5,3.7,6.4,2.8,7.5,2.8,3;0:0,7.5,2.8,1,13.8,2.8,1,18.8,7.8,1,18.8,19.2,2,18.8,20.3,17.9,21.2,16.8,21.2,1,7.5,21.2,2,6.4,21.2,5.5,20.3,5.5,19.2,1,5.5,4.8,2,5.5,3.7,6.4,2.8,7.5,2.8,3;0:0,13.8,2.8,1,13.8,6.8,2,13.8,7.35,14.25,7.8,14.8,7.8,1,18.8,7.8;0:0,12,18,1,12,11;0:0,14.263,13.263,1,12,11,1,9.737,13.263", // DocExport
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,12,6.8,1,12,16.6;0:0,9.172,13.772,1,12,16.6,1,14.828,13.772", // Download
        "3:0,6.6,18.6,2,4.1,18.6,2.2,16.7,2.2,14.3,2,2.2,12.2,3.7,10.5,5.7,10.2,2,6.3,7.2,8.9,5,12,5,2,15.1,5,17.6,7.1,18.3,10,2,20.4,10.3,21.8,12.1,21.8,14.2,2,21.8,16.6,20,18.6,17.6,18.6,3;0:0,6.6,18.6,2,4.1,18.6,2.2,16.7,2.2,14.3,2,2.2,12.2,3.7,10.5,5.7,10.2,2,6.3,7.2,8.9,5,12,5,2,15.1,5,17.6,7.1,18.3,10,2,20.4,10.3,21.8,12.1,21.8,14.2,2,21.8,16.6,20,18.6,17.6,18.6,3;0:0,12,9.6,1,12,16;0:0,9.879,13.879,1,12,16,1,14.121,13.879", // CloudDownload
        "2:0,6.2,8.8,1,17.8,8.8,1,12,15.6,3", // TriangleDown
        "2:0,8.8,6.2,1,15.6,12,1,8.8,17.8,3", // TriangleRight
        "0:0,13.6,10.4,1,19.6,4.4;0:0,14,4.4,1,19.6,4.4,1,19.6,10;0:0,10.4,13.6,1,4.4,19.6;0:0,4.4,14,1,4.4,19.6,1,10,19.6", // Fullscreen
        "0:0,19.6,4.4,1,14,10;0:0,14,4.8,1,14,10,1,19.2,10;0:0,4.4,19.6,1,10,14;0:0,4.8,14,1,10,14,1,10,19.2", // FullscreenExit
        "3:0,5.7,5,1,18.3,5,2,20.067,5,21.5,6.433,21.5,8.2,1,21.5,15.8,2,21.5,17.567,20.067,19,18.3,19,1,5.7,19,2,3.933,19,2.5,17.567,2.5,15.8,1,2.5,8.2,2,2.5,6.433,3.933,5,5.7,5,3;0:0,5.7,5,1,18.3,5,2,20.067,5,21.5,6.433,21.5,8.2,1,21.5,15.8,2,21.5,17.567,20.067,19,18.3,19,1,5.7,19,2,3.933,19,2.5,17.567,2.5,15.8,1,2.5,8.2,2,2.5,6.433,3.933,5,5.7,5,3;0:0,13.4,8.6,1,16.4,8.6,1,16.4,11.6;0:0,16.4,8.6,1,13.2,11.8;0:0,10.6,15.4,1,7.6,15.4,1,7.6,12.4;0:0,7.6,15.4,1,10.8,12.2", // RectExpand
        "0:0,13,3.8,1,17,3.8,2,18.8,3.8,20.2,5.2,20.2,7,1,20.2,17,2,20.2,18.8,18.8,20.2,17,20.2,1,13,20.2;0:0,15.5,12,1,4,12;0:0,6.828,9.172,1,4,12,1,6.828,14.828", // Exit
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;2:0,9.8,7.8,1,16.6,12,1,9.8,16.2,3", // PlayCircle
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,9.6,8.2,1,9.6,15.8;0:0,14.4,8.2,1,14.4,15.8", // PauseCircle
        "3:0,6,5,1,18,5,2,19.933,5,21.5,6.567,21.5,8.5,1,21.5,15.5,2,21.5,17.433,19.933,19,18,19,1,6,19,2,4.067,19,2.5,17.433,2.5,15.5,1,2.5,8.5,2,2.5,6.567,4.067,5,6,5,3;0:0,6,5,1,18,5,2,19.933,5,21.5,6.567,21.5,8.5,1,21.5,15.5,2,21.5,17.433,19.933,19,18,19,1,6,19,2,4.067,19,2.5,17.433,2.5,15.5,1,2.5,8.5,2,2.5,6.567,4.067,5,6,5,3;2:0,10,9,1,15.6,12,1,10,15,3", // PlayRectangle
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
        "3:0,12,3.2,1,14.527,9.321,1,21.13,9.833,1,16.09,14.129,1,17.643,20.567,1,12,17.1,1,6.357,20.567,1,7.91,14.129,1,2.87,9.833,1,9.473,9.321,3;0:0,12,3.2,1,14.527,9.321,1,21.13,9.833,1,16.09,14.129,1,17.643,20.567,1,12,17.1,1,6.357,20.567,1,7.91,14.129,1,2.87,9.833,1,9.473,9.321,3", // Star
        "2:0,12,3.2,1,14.527,9.321,1,21.13,9.833,1,16.09,14.129,1,17.643,20.567,1,12,17.1,1,6.357,20.567,1,7.91,14.129,1,2.87,9.833,1,9.473,9.321,3", // StarFill
        "3:0,12,20.6,2,12,20.6,2.8,15.3,2.8,9.1,2,2.8,6.3,5,4.2,7.7,4.2,2,9.5,4.2,11.1,5.2,12,6.7,2,12.9,5.2,14.5,4.2,16.3,4.2,2,19,4.2,21.2,6.3,21.2,9.1,2,21.2,15.3,12,20.6,12,20.6,3;0:0,12,20.6,2,12,20.6,2.8,15.3,2.8,9.1,2,2.8,6.3,5,4.2,7.7,4.2,2,9.5,4.2,11.1,5.2,12,6.7,2,12.9,5.2,14.5,4.2,16.3,4.2,2,19,4.2,21.2,6.3,21.2,9.1,2,21.2,15.3,12,20.6,12,20.6,3", // Heart
        "2:0,12,20.6,2,12,20.6,2.8,15.3,2.8,9.1,2,2.8,6.3,5,4.2,7.7,4.2,2,9.5,4.2,11.1,5.2,12,6.7,2,12.9,5.2,14.5,4.2,16.3,4.2,2,19,4.2,21.2,6.3,21.2,9.1,2,21.2,15.3,12,20.6,12,20.6,3", // HeartFill
        "0:0,4.4,12.6,1,9.4,17.6,1,19.6,6.6", // Check
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckCircle
        "2:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;5:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckCircleFill
        "3:0,12,2.2,1,14.122,4.079,1,16.9,3.513,1,17.798,6.202,1,20.487,7.1,1,19.921,9.878,1,21.8,12,1,19.921,14.122,1,20.487,16.9,1,17.798,17.798,1,16.9,20.487,1,14.122,19.921,1,12,21.8,1,9.878,19.921,1,7.1,20.487,1,6.202,17.798,1,3.513,16.9,1,4.079,14.122,1,2.2,12,1,4.079,9.878,1,3.513,7.1,1,6.202,6.202,1,7.1,3.513,1,9.878,4.079,3;0:0,12,2.2,1,14.122,4.079,1,16.9,3.513,1,17.798,6.202,1,20.487,7.1,1,19.921,9.878,1,21.8,12,1,19.921,14.122,1,20.487,16.9,1,17.798,17.798,1,16.9,20.487,1,14.122,19.921,1,12,21.8,1,9.878,19.921,1,7.1,20.487,1,6.202,17.798,1,3.513,16.9,1,4.079,14.122,1,2.2,12,1,4.079,9.878,1,3.513,7.1,1,6.202,6.202,1,7.1,3.513,1,9.878,4.079,3;0:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckSeal
        "3:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckSquare
        "2:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;5:0,7.4,12.4,1,10.6,15.6,1,16.6,9", // CheckSquareFill
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,8.8,8.8,1,15.2,15.2;0:0,15.2,8.8,1,8.8,15.2", // XCircle
        "2:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;5:0,8.8,8.8,1,15.2,15.2;5:0,15.2,8.8,1,8.8,15.2", // XCircleFill
        "0:0,12,4.2,1,12,19.8;0:0,4.2,12,1,19.8,12", // Plus
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,12,7.6,1,12,16.4;0:0,7.6,12,1,16.4,12", // PlusCircle
        "3:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,12,7.8,1,12,16.2;0:0,7.8,12,1,16.2,12", // PlusSquare
        "0:0,3.6,13.4,1,3.6,6.2,2,3.6,4.76,4.76,3.6,6.2,3.6,1,13.4,3.6;3:0,11.2,8.6,1,18,8.6,2,19.436,8.6,20.6,9.764,20.6,11.2,1,20.6,18,2,20.6,19.436,19.436,20.6,18,20.6,1,11.2,20.6,2,9.764,20.6,8.6,19.436,8.6,18,1,8.6,11.2,2,8.6,9.764,9.764,8.6,11.2,8.6,3;0:0,11.2,8.6,1,18,8.6,2,19.436,8.6,20.6,9.764,20.6,11.2,1,20.6,18,2,20.6,19.436,19.436,20.6,18,20.6,1,11.2,20.6,2,9.764,20.6,8.6,19.436,8.6,18,1,8.6,11.2,2,8.6,9.764,9.764,8.6,11.2,8.6,3;0:0,14.6,11.6,1,14.6,17.6;0:0,11.6,14.6,1,17.6,14.6", // PlusOnSquare
        "0:0,4.2,12,1,19.8,12", // Minus
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,7.6,12,1,16.4,12", // MinusCircle
        "3:0,8.6,5,1,18.4,5,2,19.9,5,21.2,6.3,21.2,7.8,1,21.2,16.2,2,21.2,17.7,19.9,19,18.4,19,1,8.6,19,1,2.8,12,3;0:0,8.6,5,1,18.4,5,2,19.9,5,21.2,6.3,21.2,7.8,1,21.2,16.2,2,21.2,17.7,19.9,19,18.4,19,1,8.6,19,1,2.8,12,3;0:0,11.6,9.6,1,16.4,14.4;0:0,16.4,9.6,1,11.6,14.4", // DeleteLeft
        "0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,5.8,5.8,1,18.2,18.2", // NoSign
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,12,11,1,12,16.6;2:0,13.4,7.7,2,13.4,8.473,12.773,9.1,12,9.1,2,11.227,9.1,10.6,8.473,10.6,7.7,2,10.6,6.927,11.227,6.3,12,6.3,2,12.773,6.3,13.4,6.927,13.4,7.7,3", // Info
        "2:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;5:0,12,11,1,12,16.6;6:0,13.4,7.7,2,13.4,8.473,12.773,9.1,12,9.1,2,11.227,9.1,10.6,8.473,10.6,7.7,2,10.6,6.927,11.227,6.3,12,6.3,2,12.773,6.3,13.4,6.927,13.4,7.7,3", // InfoFill
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,9.3,9.6,2,9.3,8.1,10.5,6.9,12.1,6.9,2,13.7,6.9,14.9,8.1,14.9,9.5,2,14.9,11.4,12.1,11.7,12.1,13.6;2:0,13.5,16.9,2,13.5,17.673,12.873,18.3,12.1,18.3,2,11.327,18.3,10.7,17.673,10.7,16.9,2,10.7,16.127,11.327,15.5,12.1,15.5,2,12.873,15.5,13.5,16.127,13.5,16.9,3", // Question
        "3:0,12,3.4,1,21.6,19.8,1,2.4,19.8,3;0:0,12,3.4,1,21.6,19.8,1,2.4,19.8,3;0:0,12,9.4,1,12,13.8;2:0,13.35,16.9,2,13.35,17.646,12.746,18.25,12,18.25,2,11.254,18.25,10.65,17.646,10.65,16.9,2,10.65,16.154,11.254,15.55,12,15.55,2,12.746,15.55,13.35,16.154,13.35,16.9,3", // Warning
        "3:0,6.5,4,1,17.5,4,2,19.4,4,21,5.6,21,7.5,1,21,13.5,2,21,15.4,19.4,17,17.5,17,1,11,17,1,6.5,20.6,1,6.5,17,2,4.6,17,3,15.4,3,13.5,1,3,7.5,2,3,5.6,4.6,4,6.5,4,3;0:0,6.5,4,1,17.5,4,2,19.4,4,21,5.6,21,7.5,1,21,13.5,2,21,15.4,19.4,17,17.5,17,1,11,17,1,6.5,20.6,1,6.5,17,2,4.6,17,3,15.4,3,13.5,1,3,7.5,2,3,5.6,4.6,4,6.5,4,3", // Bubble
        "3:0,6.5,4,1,17.5,4,2,19.4,4,21,5.6,21,7.5,1,21,13.5,2,21,15.4,19.4,17,17.5,17,1,11,17,1,6.5,20.6,1,6.5,17,2,4.6,17,3,15.4,3,13.5,1,3,7.5,2,3,5.6,4.6,4,6.5,4,3;0:0,6.5,4,1,17.5,4,2,19.4,4,21,5.6,21,7.5,1,21,13.5,2,21,15.4,19.4,17,17.5,17,1,11,17,1,6.5,20.6,1,6.5,17,2,4.6,17,3,15.4,3,13.5,1,3,7.5,2,3,5.6,4.6,4,6.5,4,3;0:0,12,7.4,1,12,10.8;2:0,13.25,13.6,2,13.25,14.29,12.69,14.85,12,14.85,2,11.31,14.85,10.75,14.29,10.75,13.6,2,10.75,12.91,11.31,12.35,12,12.35,2,12.69,12.35,13.25,12.91,13.25,13.6,3", // BubbleWarning
        "3:0,6.5,4,1,17.5,4,2,19.4,4,21,5.6,21,7.5,1,21,13.5,2,21,15.4,19.4,17,17.5,17,1,11,17,1,6.5,20.6,1,6.5,17,2,4.6,17,3,15.4,3,13.5,1,3,7.5,2,3,5.6,4.6,4,6.5,4,3;0:0,6.5,4,1,17.5,4,2,19.4,4,21,5.6,21,7.5,1,21,13.5,2,21,15.4,19.4,17,17.5,17,1,11,17,1,6.5,20.6,1,6.5,17,2,4.6,17,3,15.4,3,13.5,1,3,7.5,2,3,5.6,4.6,4,6.5,4,3;0:0,7.6,9,1,16.4,9;0:0,7.6,12.6,1,13,12.6", // Captions
        "0:0,3.5,8.1,1,3.5,5.9,2,3.5,4.58,4.58,3.5,5.9,3.5,1,8.1,3.5;0:0,20.5,8.1,1,20.5,5.9,2,20.5,4.58,19.42,3.5,18.1,3.5,1,15.9,3.5;0:0,3.5,15.9,1,3.5,18.1,2,3.5,19.42,4.58,20.5,5.9,20.5,1,8.1,20.5;0:0,20.5,15.9,1,20.5,18.1,2,20.5,19.42,19.42,20.5,18.1,20.5,1,15.9,20.5;3:0,17,12,2,17,14.761,14.761,17,12,17,2,9.239,17,7,14.761,7,12,2,7,9.239,9.239,7,12,7,2,14.761,7,17,9.239,17,12,3;2:0,14.6,12,2,14.6,13.436,13.436,14.6,12,14.6,2,10.564,14.6,9.4,13.436,9.4,12,2,9.4,10.564,10.564,9.4,12,9.4,2,13.436,9.4,14.6,10.564,14.6,12,3", // Viewfinder
        "0:0,3.5,8.1,1,3.5,5.9,2,3.5,4.58,4.58,3.5,5.9,3.5,1,8.1,3.5;0:0,20.5,8.1,1,20.5,5.9,2,20.5,4.58,19.42,3.5,18.1,3.5,1,15.9,3.5;0:0,3.5,15.9,1,3.5,18.1,2,3.5,19.42,4.58,20.5,5.9,20.5,1,8.1,20.5;0:0,20.5,15.9,1,20.5,18.1,2,20.5,19.42,19.42,20.5,18.1,20.5,1,15.9,20.5;3:0,9,8.6,1,15,8.6,2,16.105,8.6,17,9.495,17,10.6,1,17,14.2,2,17,15.305,16.105,16.2,15,16.2,1,9,16.2,2,7.895,16.2,7,15.305,7,14.2,1,7,10.6,2,7,9.495,7.895,8.6,9,8.6,3;0:0,9,8.6,1,15,8.6,2,16.105,8.6,17,9.495,17,10.6,1,17,14.2,2,17,15.305,16.105,16.2,15,16.2,1,9,16.2,2,7.895,16.2,7,15.305,7,14.2,1,7,10.6,2,7,9.495,7.895,8.6,9,8.6,3;2:0,13.8,12.4,2,13.8,13.394,12.994,14.2,12,14.2,2,11.006,14.2,10.2,13.394,10.2,12.4,2,10.2,11.406,11.006,10.6,12,10.6,2,12.994,10.6,13.8,11.406,13.8,12.4,3", // CameraViewfinder
        "3:0,5.4,6.4,1,12.6,6.4,2,14.257,6.4,15.6,7.743,15.6,9.4,1,15.6,14.6,2,15.6,16.257,14.257,17.6,12.6,17.6,1,5.4,17.6,2,3.743,17.6,2.4,16.257,2.4,14.6,1,2.4,9.4,2,2.4,7.743,3.743,6.4,5.4,6.4,3;0:0,5.4,6.4,1,12.6,6.4,2,14.257,6.4,15.6,7.743,15.6,9.4,1,15.6,14.6,2,15.6,16.257,14.257,17.6,12.6,17.6,1,5.4,17.6,2,3.743,17.6,2.4,16.257,2.4,14.6,1,2.4,9.4,2,2.4,7.743,3.743,6.4,5.4,6.4,3;2:0,16.6,10.4,1,21.4,7.6,1,21.4,16.4,1,16.6,13.6,3", // Videocam
        "3:0,6.1,3,1,17.9,3,2,19.336,3,20.5,4.164,20.5,5.6,1,20.5,18.4,2,20.5,19.836,19.336,21,17.9,21,1,6.1,21,2,4.664,21,3.5,19.836,3.5,18.4,1,3.5,5.6,2,3.5,4.164,4.664,3,6.1,3,3;0:0,6.1,3,1,17.9,3,2,19.336,3,20.5,4.164,20.5,5.6,1,20.5,18.4,2,20.5,19.836,19.336,21,17.9,21,1,6.1,21,2,4.664,21,3.5,19.836,3.5,18.4,1,3.5,5.6,2,3.5,4.164,4.664,3,6.1,3,3;0:0,8.2,3,1,8.2,21;0:0,15.8,3,1,15.8,21;0:0,3.5,8,1,8.2,8;0:0,3.5,12,1,8.2,12;0:0,3.5,16,1,8.2,16;0:0,15.8,8,1,20.5,8;0:0,15.8,12,1,20.5,12;0:0,15.8,16,1,20.5,16", // Film
        "3:0,5.7,4,1,18.3,4,2,20.067,4,21.5,5.433,21.5,7.2,1,21.5,16.8,2,21.5,18.567,20.067,20,18.3,20,1,5.7,20,2,3.933,20,2.5,18.567,2.5,16.8,1,2.5,7.2,2,2.5,5.433,3.933,4,5.7,4,3;0:0,5.7,4,1,18.3,4,2,20.067,4,21.5,5.433,21.5,7.2,1,21.5,16.8,2,21.5,18.567,20.067,20,18.3,20,1,5.7,20,2,3.933,20,2.5,18.567,2.5,16.8,1,2.5,7.2,2,2.5,5.433,3.933,4,5.7,4,3;2:0,5,17.433,1,9.667,11.6,1,13.167,15.294,1,15.5,12.961,1,19,17.433,3;2:0,18,8.6,2,18,9.594,17.194,10.4,16.2,10.4,2,15.206,10.4,14.4,9.594,14.4,8.6,2,14.4,7.606,15.206,6.8,16.2,6.8,2,17.194,6.8,18,7.606,18,8.6,3", // Photo
        "0:0,6.4,3,1,17.2,3,2,19.3,3,21,4.7,21,6.8,1,21,16.4;3:0,5.6,7,1,15,7,2,16.546,7,17.8,8.254,17.8,9.8,1,17.8,17.8,2,17.8,19.346,16.546,20.6,15,20.6,1,5.6,20.6,2,4.054,20.6,2.8,19.346,2.8,17.8,1,2.8,9.8,2,2.8,8.254,4.054,7,5.6,7,3;0:0,5.6,7,1,15,7,2,16.546,7,17.8,8.254,17.8,9.8,1,17.8,17.8,2,17.8,19.346,16.546,20.6,15,20.6,1,5.6,20.6,2,4.054,20.6,2.8,19.346,2.8,17.8,1,2.8,9.8,2,2.8,8.254,4.054,7,5.6,7,3;2:0,5,17.9,1,8.6,13.4,1,11.3,16.25,1,13.1,14.45,1,15.8,17.9,3", // PhotoStack
        "3:0,5.5,4.6,1,18.5,4.6,2,20.157,4.6,21.5,5.943,21.5,7.6,1,21.5,14.6,2,21.5,16.257,20.157,17.6,18.5,17.6,1,5.5,17.6,2,3.843,17.6,2.5,16.257,2.5,14.6,1,2.5,7.6,2,2.5,5.943,3.843,4.6,5.5,4.6,3;0:0,5.5,4.6,1,18.5,4.6,2,20.157,4.6,21.5,5.943,21.5,7.6,1,21.5,14.6,2,21.5,16.257,20.157,17.6,18.5,17.6,1,5.5,17.6,2,3.843,17.6,2.5,16.257,2.5,14.6,1,2.5,7.6,2,2.5,5.943,3.843,4.6,5.5,4.6,3;0:0,8.4,21,1,15.6,21", // Tv
        "2:0,11.2,17.6,2,11.2,19.367,9.767,20.8,8,20.8,2,6.233,20.8,4.8,19.367,4.8,17.6,2,4.8,15.833,6.233,14.4,8,14.4,2,9.767,14.4,11.2,15.833,11.2,17.6,3;0:0,11.1,17.6,1,11.1,3.8;0:0,11.1,3.8,2,12.6,6.6,17.6,6.4,17.6,10.4", // MusicNote
        "2:0,9.4,17.8,2,9.4,19.346,8.146,20.6,6.6,20.6,2,5.054,20.6,3.8,19.346,3.8,17.8,2,3.8,16.254,5.054,15,6.6,15,2,8.146,15,9.4,16.254,9.4,17.8,3;2:0,19.4,15.8,2,19.4,17.346,18.146,18.6,16.6,18.6,2,15.054,18.6,13.8,17.346,13.8,15.8,2,13.8,14.254,15.054,13,16.6,13,2,18.146,13,19.4,14.254,19.4,15.8,3;0:0,9.4,17.8,1,9.4,6.2;0:0,19.4,15.8,1,19.4,4.2;0:0,9.4,6.2,1,19.4,4.2", // MusicNotes
        "3:0,12,2.4,1,12,2.4,2,13.988,2.4,15.6,4.012,15.6,6,1,15.6,11.2,2,15.6,13.188,13.988,14.8,12,14.8,1,12,14.8,2,10.012,14.8,8.4,13.188,8.4,11.2,1,8.4,6,2,8.4,4.012,10.012,2.4,12,2.4,3;0:0,12,2.4,1,12,2.4,2,13.988,2.4,15.6,4.012,15.6,6,1,15.6,11.2,2,15.6,13.188,13.988,14.8,12,14.8,1,12,14.8,2,10.012,14.8,8.4,13.188,8.4,11.2,1,8.4,6,2,8.4,4.012,10.012,2.4,12,2.4,3;0:0,5,11.2,2,5,15.1,8.1,18.2,12,18.2,2,15.9,18.2,19,15.1,19,11.2;0:0,12,18.2,1,12,21.6", // Mic
        "0:0,3.6,10.4,1,3.6,13.6;0:0,7.7,7,1,7.7,17;0:0,11.8,3.8,1,11.8,20.2;0:0,15.9,8,1,15.9,16;0:0,20,5.8,1,20,18.2", // Waveform
        "0:0,2.4,12,1,6.4,12,1,8.6,6.2,1,12,18.6,1,14.6,9,1,16.4,12,1,21.6,12", // Pulse
        "3:0,9,3.4,1,15,3.4,1,19.6,20.6,1,4.4,20.6,3;0:0,9,3.4,1,15,3.4,1,19.6,20.6,1,4.4,20.6,3;0:0,12,15.6,1,17.2,6.4;2:0,13.7,15.6,2,13.7,16.539,12.939,17.3,12,17.3,2,11.061,17.3,10.3,16.539,10.3,15.6,2,10.3,14.661,11.061,13.9,12,13.9,2,12.939,13.9,13.7,14.661,13.7,15.6,3", // Metronome
        "3:0,6.51,6.5,1,17.49,6.5,2,17.496,6.5,17.5,6.504,17.5,6.51,1,17.5,17.49,2,17.5,17.496,17.496,17.5,17.49,17.5,1,6.51,17.5,2,6.504,17.5,6.5,17.496,6.5,17.49,1,6.5,6.51,2,6.5,6.504,6.504,6.5,6.51,6.5,3;0:0,6.5,2.5,1,6.5,15.5,2,6.5,16.6,7.4,17.5,8.5,17.5,1,21.5,17.5;0:0,2.5,6.5,1,15.5,6.5,2,16.6,6.5,17.5,7.4,17.5,8.5,1,17.5,21.5", // Crop
        "3:0,9.6,17.4,2,9.6,19.057,8.257,20.4,6.6,20.4,2,4.943,20.4,3.6,19.057,3.6,17.4,2,3.6,15.743,4.943,14.4,6.6,14.4,2,8.257,14.4,9.6,15.743,9.6,17.4,3;0:0,9.6,17.4,2,9.6,19.057,8.257,20.4,6.6,20.4,2,4.943,20.4,3.6,19.057,3.6,17.4,2,3.6,15.743,4.943,14.4,6.6,14.4,2,8.257,14.4,9.6,15.743,9.6,17.4,3;3:0,20.4,17.4,2,20.4,19.057,19.057,20.4,17.4,20.4,2,15.743,20.4,14.4,19.057,14.4,17.4,2,14.4,15.743,15.743,14.4,17.4,14.4,2,19.057,14.4,20.4,15.743,20.4,17.4,3;0:0,20.4,17.4,2,20.4,19.057,19.057,20.4,17.4,20.4,2,15.743,20.4,14.4,19.057,14.4,17.4,2,14.4,15.743,15.743,14.4,17.4,14.4,2,19.057,14.4,20.4,15.743,20.4,17.4,3;0:0,8.7,15.2,1,17.6,3.4;0:0,15.3,15.2,1,6.4,3.4", // Scissors
        "0:0,20.4,3.6,1,12.4,11.6;2:0,10.6,11.9,2,8.3,11.6,6.4,13.3,6.2,15.6,2,6.1,17.4,5.2,18.6,3.4,19.4,2,6,20.8,9.6,20.7,11.5,18.7,2,12.9,17.2,12.9,14.5,10.6,11.9,3", // Paintbrush
        "3:0,3.8,20.2,1,5,16,1,12.8,8.2,1,15.8,11.2,1,8,19,3;0:0,3.8,20.2,1,5,16,1,12.8,8.2,1,15.8,11.2,1,8,19,3;0:0,11.2,6.6,1,17.4,12.8;2:0,20.6,6.4,2,20.6,8.057,19.257,9.4,17.6,9.4,2,15.943,9.4,14.6,8.057,14.6,6.4,2,14.6,4.743,15.943,3.4,17.6,3.4,2,19.257,3.4,20.6,4.743,20.6,6.4,3", // Eyedropper
        "3:0,17.2,8.2,2,17.2,11.072,14.872,13.4,12,13.4,2,9.128,13.4,6.8,11.072,6.8,8.2,2,6.8,5.328,9.128,3,12,3,2,14.872,3,17.2,5.328,17.2,8.2,3;0:0,17.2,8.2,2,17.2,11.072,14.872,13.4,12,13.4,2,9.128,13.4,6.8,11.072,6.8,8.2,2,6.8,5.328,9.128,3,12,3,2,14.872,3,17.2,5.328,17.2,8.2,3;3:0,13.5,14.8,2,13.5,17.672,11.172,20,8.3,20,2,5.428,20,3.1,17.672,3.1,14.8,2,3.1,11.928,5.428,9.6,8.3,9.6,2,11.172,9.6,13.5,11.928,13.5,14.8,3;0:0,13.5,14.8,2,13.5,17.672,11.172,20,8.3,20,2,5.428,20,3.1,17.672,3.1,14.8,2,3.1,11.928,5.428,9.6,8.3,9.6,2,11.172,9.6,13.5,11.928,13.5,14.8,3;3:0,20.9,14.8,2,20.9,17.672,18.572,20,15.7,20,2,12.828,20,10.5,17.672,10.5,14.8,2,10.5,11.928,12.828,9.6,15.7,9.6,2,18.572,9.6,20.9,11.928,20.9,14.8,3;0:0,20.9,14.8,2,20.9,17.672,18.572,20,15.7,20,2,12.828,20,10.5,17.672,10.5,14.8,2,10.5,11.928,12.828,9.6,15.7,9.6,2,18.572,9.6,20.9,11.928,20.9,14.8,3", // ColorFilter
        "3:0,12,2.6,2,12,2.6,19.2,10.2,19.2,14.5,2,19.2,18.5,16,21.4,12,21.4,2,8,21.4,4.8,18.5,4.8,14.5,2,4.8,10.2,12,2.6,12,2.6,3;0:0,12,2.6,2,12,2.6,19.2,10.2,19.2,14.5,2,19.2,18.5,16,21.4,12,21.4,2,8,21.4,4.8,18.5,4.8,14.5,2,4.8,10.2,12,2.6,12,2.6,3", // Drop
        "2:0,12,2.6,2,12,2.6,19.2,10.2,19.2,14.5,2,19.2,18.5,16,21.4,12,21.4,2,8,21.4,4.8,18.5,4.8,14.5,2,4.8,10.2,12,2.6,12,2.6,3", // DropFill
        "0:0,2.6,19,1,7.8,5,1,13,19;0:0,4.6,14.2,1,11,14.2;0:0,20.7,15.6,2,20.7,17.423,19.223,18.9,17.4,18.9,2,15.577,18.9,14.1,17.423,14.1,15.6,2,14.1,13.777,15.577,12.3,17.4,12.3,2,19.223,12.3,20.7,13.777,20.7,15.6,3;0:0,20.7,11.4,1,20.7,19", // TextFormat
        "0:0,3.4,15.4,2,6,9,8,7,9.6,9.2,2,11.1,11.4,8.4,17,10.8,17.6,2,13.2,18.2,14.6,9,17,9.4,2,19.4,9.8,18,15.2,20.6,15.2", // Squiggle
        "3:0,7.5,12.6,1,7.5,7,2,7.5,6.2,8.2,5.5,9,5.5,2,9.8,5.5,10.5,6.2,10.5,7,1,10.5,4.8,2,10.5,4,11.2,3.3,12,3.3,2,12.8,3.3,13.5,4,13.5,4.8,1,13.5,5.8,2,13.5,5,14.2,4.3,15,4.3,2,15.8,4.3,16.5,5,16.5,5.8,1,16.5,9,2,16.5,8.2,17.2,7.5,18,7.5,2,18.8,7.5,19.5,8.2,19.5,9,1,19.5,14.4,2,19.5,18.2,16.8,20.8,13.2,20.8,2,10.8,20.8,9.2,19.8,8,18.2,1,4.6,13.9,2,4,13.1,4.2,12.1,5,11.6,2,5.8,11.1,6.8,11.4,7.3,12.1,3;0:0,7.5,12.6,1,7.5,7,2,7.5,6.2,8.2,5.5,9,5.5,2,9.8,5.5,10.5,6.2,10.5,7,1,10.5,4.8,2,10.5,4,11.2,3.3,12,3.3,2,12.8,3.3,13.5,4,13.5,4.8,1,13.5,5.8,2,13.5,5,14.2,4.3,15,4.3,2,15.8,4.3,16.5,5,16.5,5.8,1,16.5,9,2,16.5,8.2,17.2,7.5,18,7.5,2,18.8,7.5,19.5,8.2,19.5,9,1,19.5,14.4,2,19.5,18.2,16.8,20.8,13.2,20.8,2,10.8,20.8,9.2,19.8,8,18.2,1,4.6,13.9,2,4,13.1,4.2,12.1,5,11.6,2,5.8,11.1,6.8,11.4,7.3,12.1,3", // Hand
        "3:0,13.6,2.4,1,5.2,13.6,1,11.4,13.6,1,10.4,21.6,1,18.8,10.4,1,12.6,10.4,3;0:0,13.6,2.4,1,5.2,13.6,1,11.4,13.6,1,10.4,21.6,1,18.8,10.4,1,12.6,10.4,3", // Bolt
        "0:0,12,3,1,12,21;0:0,9.4,4.4,1,12,6.6,1,14.6,4.4;0:0,9.4,19.6,1,12,17.4,1,14.6,19.6;0:0,19.794,7.5,1,4.206,16.5;0:0,17.282,5.948,1,16.677,9.3,1,19.882,10.452;0:0,4.118,13.548,1,7.323,14.7,1,6.718,18.052;0:0,19.794,16.5,1,4.206,7.5;0:0,19.882,13.548,1,16.677,14.7,1,17.282,18.052;0:0,6.718,5.948,1,7.323,9.3,1,4.118,10.452", // Snow
        "3:0,20.609,7.351,2,21.265,9.799,20.195,12.382,18,13.65,2,15.805,14.917,13.032,14.552,11.24,12.76,2,9.448,10.968,9.083,8.195,10.35,6,2,11.618,3.805,14.201,2.735,16.649,3.391,1,16.6,7.4,1,20.609,7.351;0:0,20.609,7.351,2,21.265,9.799,20.195,12.382,18,13.65,2,15.805,14.917,13.032,14.552,11.24,12.76,2,9.448,10.968,9.083,8.195,10.35,6,2,11.618,3.805,14.201,2.735,16.649,3.391,1,16.6,7.4,1,20.609,7.351;0:0,4.2,19.8,1,11.2,12.8", // Wrench
        "0:0,3.4,6,1,20.6,6;0:0,3.4,12,1,20.6,12;0:0,3.4,18,1,20.6,18;2:0,18,6,2,18,7.436,16.836,8.6,15.4,8.6,2,13.964,8.6,12.8,7.436,12.8,6,2,12.8,4.564,13.964,3.4,15.4,3.4,2,16.836,3.4,18,4.564,18,6,3;2:0,11.2,12,2,11.2,13.436,10.036,14.6,8.6,14.6,2,7.164,14.6,6,13.436,6,12,2,6,10.564,7.164,9.4,8.6,9.4,2,10.036,9.4,11.2,10.564,11.2,12,3;2:0,15.8,18,2,15.8,19.436,14.636,20.6,13.2,20.6,2,11.764,20.6,10.6,19.436,10.6,18,2,10.6,16.564,11.764,15.4,13.2,15.4,2,14.636,15.4,15.8,16.564,15.8,18,3", // Sliders
        "3:0,6,3.4,1,18,3.4,2,19.436,3.4,20.6,4.564,20.6,6,1,20.6,11,2,20.6,12.436,19.436,13.6,18,13.6,1,6,13.6,2,4.564,13.6,3.4,12.436,3.4,11,1,3.4,6,2,3.4,4.564,4.564,3.4,6,3.4,3;0:0,6,3.4,1,18,3.4,2,19.436,3.4,20.6,4.564,20.6,6,1,20.6,11,2,20.6,12.436,19.436,13.6,18,13.6,1,6,13.6,2,4.564,13.6,3.4,12.436,3.4,11,1,3.4,6,2,3.4,4.564,4.564,3.4,6,3.4,3;0:0,3.4,18.6,1,20.6,18.6;2:0,16.5,18.6,2,16.5,19.981,15.381,21.1,14,21.1,2,12.619,21.1,11.5,19.981,11.5,18.6,2,11.5,17.219,12.619,16.1,14,16.1,2,15.381,16.1,16.5,17.219,16.5,18.6,3", // SliderBelowRect
        "3:0,19.8,13.6,2,19.8,17.908,16.308,21.4,12,21.4,2,7.692,21.4,4.2,17.908,4.2,13.6,2,4.2,9.292,7.692,5.8,12,5.8,2,16.308,5.8,19.8,9.292,19.8,13.6,3;0:0,19.8,13.6,2,19.8,17.908,16.308,21.4,12,21.4,2,7.692,21.4,4.2,17.908,4.2,13.6,2,4.2,9.292,7.692,5.8,12,5.8,2,16.308,5.8,19.8,9.292,19.8,13.6,3;0:0,9.8,2.6,1,14.2,2.6;0:0,12,2.6,1,12,5.8;0:0,12,13.6,1,15.2,10.4", // Timer
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,12,6.8,1,12,12,1,15.6,14.2", // Clock
        "3:0,3.8,16,2,3.8,10.6,7.4,7,12,7,2,16.6,7,20.2,10.6,20.2,16,3;0:0,3.8,16,2,3.8,10.6,7.4,7,12,7,2,16.6,7,20.2,10.6,20.2,16,3;0:0,7,16,1,7,19.2;0:0,17,16,1,17,19.2;2:0,22.8,12.4,2,22.8,13.394,21.994,14.2,21,14.2,2,20.006,14.2,19.2,13.394,19.2,12.4,2,19.2,11.406,20.006,10.6,21,10.6,2,21.994,10.6,22.8,11.406,22.8,12.4,3;0:0,12,7,1,12,16", // Tortoise
        "3:0,7.5,11,1,12.9,11,2,15.275,11,17.2,12.925,17.2,15.3,1,17.2,15.3,2,17.2,17.675,15.275,19.6,12.9,19.6,1,7.5,19.6,2,5.125,19.6,3.2,17.675,3.2,15.3,1,3.2,15.3,2,3.2,12.925,5.125,11,7.5,11,3;0:0,7.5,11,1,12.9,11,2,15.275,11,17.2,12.925,17.2,15.3,1,17.2,15.3,2,17.2,17.675,15.275,19.6,12.9,19.6,1,7.5,19.6,2,5.125,19.6,3.2,17.675,3.2,15.3,1,3.2,15.3,2,3.2,12.925,5.125,11,7.5,11,3;3:0,20.8,10.6,2,20.8,12.367,19.367,13.8,17.6,13.8,2,15.833,13.8,14.4,12.367,14.4,10.6,2,14.4,8.833,15.833,7.4,17.6,7.4,2,19.367,7.4,20.8,8.833,20.8,10.6,3;0:0,20.8,10.6,2,20.8,12.367,19.367,13.8,17.6,13.8,2,15.833,13.8,14.4,12.367,14.4,10.6,2,14.4,8.833,15.833,7.4,17.6,7.4,2,19.367,7.4,20.8,8.833,20.8,10.6,3;0:0,16.4,7.6,1,14.8,2.8;0:0,19.2,7.7,1,19.8,2.9;2:0,4.1,13.4,2,4.1,14.118,3.518,14.7,2.8,14.7,2,2.082,14.7,1.5,14.118,1.5,13.4,2,1.5,12.682,2.082,12.1,2.8,12.1,2,3.518,12.1,4.1,12.682,4.1,13.4,3", // Hare
        "3:0,6,8,1,18,8,2,19.657,8,21,9.343,21,11,1,21,17.6,2,21,19.257,19.657,20.6,18,20.6,1,6,20.6,2,4.343,20.6,3,19.257,3,17.6,1,3,11,2,3,9.343,4.343,8,6,8,3;0:0,6,8,1,18,8,2,19.657,8,21,9.343,21,11,1,21,17.6,2,21,19.257,19.657,20.6,18,20.6,1,6,20.6,2,4.343,20.6,3,19.257,3,17.6,1,3,11,2,3,9.343,4.343,8,6,8,3;0:0,5.6,5,1,18.4,5;0:0,8.2,2.2,1,15.8,2.2", // RectStack
        "3:0,3.8,5.4,1,6.4,5.4,2,7.173,5.4,7.8,6.027,7.8,6.8,1,7.8,9.8,2,7.8,10.573,7.173,11.2,6.4,11.2,1,3.8,11.2,2,3.027,11.2,2.4,10.573,2.4,9.8,1,2.4,6.8,2,2.4,6.027,3.027,5.4,3.8,5.4,3;0:0,3.8,5.4,1,6.4,5.4,2,7.173,5.4,7.8,6.027,7.8,6.8,1,7.8,9.8,2,7.8,10.573,7.173,11.2,6.4,11.2,1,3.8,11.2,2,3.027,11.2,2.4,10.573,2.4,9.8,1,2.4,6.8,2,2.4,6.027,3.027,5.4,3.8,5.4,3;0:0,10.7,5.4,1,13.3,5.4,2,14.073,5.4,14.7,6.027,14.7,6.8,1,14.7,9.8,2,14.7,10.573,14.073,11.2,13.3,11.2,1,10.7,11.2,2,9.927,11.2,9.3,10.573,9.3,9.8,1,9.3,6.8,2,9.3,6.027,9.927,5.4,10.7,5.4,3;0:0,17.6,5.4,1,20.2,5.4,2,20.973,5.4,21.6,6.027,21.6,6.8,1,21.6,9.8,2,21.6,10.573,20.973,11.2,20.2,11.2,1,17.6,11.2,2,16.827,11.2,16.2,10.573,16.2,9.8,1,16.2,6.8,2,16.2,6.027,16.827,5.4,17.6,5.4,3;0:0,3.8,12.8,1,6.4,12.8,2,7.173,12.8,7.8,13.427,7.8,14.2,1,7.8,17.2,2,7.8,17.973,7.173,18.6,6.4,18.6,1,3.8,18.6,2,3.027,18.6,2.4,17.973,2.4,17.2,1,2.4,14.2,2,2.4,13.427,3.027,12.8,3.8,12.8,3;0:0,10.7,12.8,1,13.3,12.8,2,14.073,12.8,14.7,13.427,14.7,14.2,1,14.7,17.2,2,14.7,17.973,14.073,18.6,13.3,18.6,1,10.7,18.6,2,9.927,18.6,9.3,17.973,9.3,17.2,1,9.3,14.2,2,9.3,13.427,9.927,12.8,10.7,12.8,3;0:0,17.6,12.8,1,20.2,12.8,2,20.973,12.8,21.6,13.427,21.6,14.2,1,21.6,17.2,2,21.6,17.973,20.973,18.6,20.2,18.6,1,17.6,18.6,2,16.827,18.6,16.2,17.973,16.2,17.2,1,16.2,14.2,2,16.2,13.427,16.827,12.8,17.6,12.8,3", // Grid3x2
        "3:0,12,3.5,1,7.5,3.5,2,5.3,3.5,3.5,5.3,3.5,7.5,1,3.5,12,1,12,12,3;0:0,7.5,3.5,1,16.5,3.5,2,18.709,3.5,20.5,5.291,20.5,7.5,1,20.5,16.5,2,20.5,18.709,18.709,20.5,16.5,20.5,1,7.5,20.5,2,5.291,20.5,3.5,18.709,3.5,16.5,1,3.5,7.5,2,3.5,5.291,5.291,3.5,7.5,3.5,3;0:0,12,3.5,1,12,20.5;0:0,3.5,12,1,20.5,12", // Split2x2
        "0:0,6.4,3,1,17.6,3,2,19.478,3,21,4.522,21,6.4,1,21,17.6,2,21,19.478,19.478,21,17.6,21,1,6.4,21,2,4.522,21,3,19.478,3,17.6,1,3,6.4,2,3,4.522,4.522,3,6.4,3,3;0:0,9,3,1,9,21;0:0,15,3,1,15,21;0:0,3,9,1,21,9;0:0,3,15,1,21,15", // Grid
        "2:0,4.3,3.2,1,6.7,3.2,2,7.308,3.2,7.8,3.692,7.8,4.3,1,7.8,6.7,2,7.8,7.308,7.308,7.8,6.7,7.8,1,4.3,7.8,2,3.692,7.8,3.2,7.308,3.2,6.7,1,3.2,4.3,2,3.2,3.692,3.692,3.2,4.3,3.2,3;3:0,4.3,9.7,1,6.7,9.7,2,7.308,9.7,7.8,10.192,7.8,10.8,1,7.8,13.2,2,7.8,13.808,7.308,14.3,6.7,14.3,1,4.3,14.3,2,3.692,14.3,3.2,13.808,3.2,13.2,1,3.2,10.8,2,3.2,10.192,3.692,9.7,4.3,9.7,3;2:0,4.3,16.2,1,6.7,16.2,2,7.308,16.2,7.8,16.692,7.8,17.3,1,7.8,19.7,2,7.8,20.308,7.308,20.8,6.7,20.8,1,4.3,20.8,2,3.692,20.8,3.2,20.308,3.2,19.7,1,3.2,17.3,2,3.2,16.692,3.692,16.2,4.3,16.2,3;3:0,10.8,3.2,1,13.2,3.2,2,13.808,3.2,14.3,3.692,14.3,4.3,1,14.3,6.7,2,14.3,7.308,13.808,7.8,13.2,7.8,1,10.8,7.8,2,10.192,7.8,9.7,7.308,9.7,6.7,1,9.7,4.3,2,9.7,3.692,10.192,3.2,10.8,3.2,3;2:0,10.8,9.7,1,13.2,9.7,2,13.808,9.7,14.3,10.192,14.3,10.8,1,14.3,13.2,2,14.3,13.808,13.808,14.3,13.2,14.3,1,10.8,14.3,2,10.192,14.3,9.7,13.808,9.7,13.2,1,9.7,10.8,2,9.7,10.192,10.192,9.7,10.8,9.7,3;3:0,10.8,16.2,1,13.2,16.2,2,13.808,16.2,14.3,16.692,14.3,17.3,1,14.3,19.7,2,14.3,20.308,13.808,20.8,13.2,20.8,1,10.8,20.8,2,10.192,20.8,9.7,20.308,9.7,19.7,1,9.7,17.3,2,9.7,16.692,10.192,16.2,10.8,16.2,3;2:0,17.3,3.2,1,19.7,3.2,2,20.308,3.2,20.8,3.692,20.8,4.3,1,20.8,6.7,2,20.8,7.308,20.308,7.8,19.7,7.8,1,17.3,7.8,2,16.692,7.8,16.2,7.308,16.2,6.7,1,16.2,4.3,2,16.2,3.692,16.692,3.2,17.3,3.2,3;3:0,17.3,9.7,1,19.7,9.7,2,20.308,9.7,20.8,10.192,20.8,10.8,1,20.8,13.2,2,20.8,13.808,20.308,14.3,19.7,14.3,1,17.3,14.3,2,16.692,14.3,16.2,13.808,16.2,13.2,1,16.2,10.8,2,16.2,10.192,16.692,9.7,17.3,9.7,3;2:0,17.3,16.2,1,19.7,16.2,2,20.308,16.2,20.8,16.692,20.8,17.3,1,20.8,19.7,2,20.8,20.308,20.308,20.8,19.7,20.8,1,17.3,20.8,2,16.692,20.8,16.2,20.308,16.2,19.7,1,16.2,17.3,2,16.2,16.692,16.692,16.2,17.3,16.2,3", // PixelGrid
        "2:0,6.9,5,2,6.9,6.049,6.049,6.9,5,6.9,2,3.951,6.9,3.1,6.049,3.1,5,2,3.1,3.951,3.951,3.1,5,3.1,2,6.049,3.1,6.9,3.951,6.9,5,3;2:0,6.9,12,2,6.9,13.049,6.049,13.9,5,13.9,2,3.951,13.9,3.1,13.049,3.1,12,2,3.1,10.951,3.951,10.1,5,10.1,2,6.049,10.1,6.9,10.951,6.9,12,3;2:0,6.9,19,2,6.9,20.049,6.049,20.9,5,20.9,2,3.951,20.9,3.1,20.049,3.1,19,2,3.1,17.951,3.951,17.1,5,17.1,2,6.049,17.1,6.9,17.951,6.9,19,3;2:0,13.9,5,2,13.9,6.049,13.049,6.9,12,6.9,2,10.951,6.9,10.1,6.049,10.1,5,2,10.1,3.951,10.951,3.1,12,3.1,2,13.049,3.1,13.9,3.951,13.9,5,3;2:0,13.9,12,2,13.9,13.049,13.049,13.9,12,13.9,2,10.951,13.9,10.1,13.049,10.1,12,2,10.1,10.951,10.951,10.1,12,10.1,2,13.049,10.1,13.9,10.951,13.9,12,3;2:0,13.9,19,2,13.9,20.049,13.049,20.9,12,20.9,2,10.951,20.9,10.1,20.049,10.1,19,2,10.1,17.951,10.951,17.1,12,17.1,2,13.049,17.1,13.9,17.951,13.9,19,3;2:0,20.9,5,2,20.9,6.049,20.049,6.9,19,6.9,2,17.951,6.9,17.1,6.049,17.1,5,2,17.1,3.951,17.951,3.1,19,3.1,2,20.049,3.1,20.9,3.951,20.9,5,3;2:0,20.9,12,2,20.9,13.049,20.049,13.9,19,13.9,2,17.951,13.9,17.1,13.049,17.1,12,2,17.1,10.951,17.951,10.1,19,10.1,2,20.049,10.1,20.9,10.951,20.9,12,3;2:0,20.9,19,2,20.9,20.049,20.049,20.9,19,20.9,2,17.951,20.9,17.1,20.049,17.1,19,2,17.1,17.951,17.951,17.1,19,17.1,2,20.049,17.1,20.9,17.951,20.9,19,3", // DotGrid
        "2:0,14,12,2,14,13.105,13.105,14,12,14,2,10.895,14,10,13.105,10,12,2,10,10.895,10.895,10,12,10,2,13.105,10,14,10.895,14,12,3;2:0,20.062,15.5,2,20.062,16.605,19.167,17.5,18.062,17.5,2,16.958,17.5,16.062,16.605,16.062,15.5,2,16.062,14.395,16.958,13.5,18.062,13.5,2,19.167,13.5,20.062,14.395,20.062,15.5,3;2:0,14,19,2,14,20.105,13.105,21,12,21,2,10.895,21,10,20.105,10,19,2,10,17.895,10.895,17,12,17,2,13.105,17,14,17.895,14,19,3;2:0,7.938,15.5,2,7.938,16.605,7.042,17.5,5.938,17.5,2,4.833,17.5,3.938,16.605,3.938,15.5,2,3.938,14.395,4.833,13.5,5.938,13.5,2,7.042,13.5,7.938,14.395,7.938,15.5,3;2:0,7.938,8.5,2,7.938,9.605,7.042,10.5,5.938,10.5,2,4.833,10.5,3.938,9.605,3.938,8.5,2,3.938,7.395,4.833,6.5,5.938,6.5,2,7.042,6.5,7.938,7.395,7.938,8.5,3;2:0,14,5,2,14,6.105,13.105,7,12,7,2,10.895,7,10,6.105,10,5,2,10,3.895,10.895,3,12,3,2,13.105,3,14,3.895,14,5,3;2:0,20.062,8.5,2,20.062,9.605,19.167,10.5,18.062,10.5,2,16.958,10.5,16.062,9.605,16.062,8.5,2,16.062,7.395,16.958,6.5,18.062,6.5,2,19.167,6.5,20.062,7.395,20.062,8.5,3", // DotHex
        "3:0,3,9.5,1,3,7.2,2,3,5.4,4.4,4,6.2,4,1,17.8,4,2,19.6,4,21,5.4,21,7.2,1,21,9.5,3;0:0,6.2,4,1,17.8,4,2,19.567,4,21,5.433,21,7.2,1,21,16.8,2,21,18.567,19.567,20,17.8,20,1,6.2,20,2,4.433,20,3,18.567,3,16.8,1,3,7.2,2,3,5.433,4.433,4,6.2,4,3;0:0,3,9.5,1,21,9.5;0:0,9.5,9.5,1,9.5,20", // Table
        "3:0,2.5,15,1,21.5,15,1,21.5,16.8,2,21.5,18.6,20.1,20,18.3,20,1,5.7,20,2,3.9,20,2.5,18.6,2.5,16.8,3;0:0,5.7,4,1,18.3,4,2,20.067,4,21.5,5.433,21.5,7.2,1,21.5,16.8,2,21.5,18.567,20.067,20,18.3,20,1,5.7,20,2,3.933,20,2.5,18.567,2.5,16.8,1,2.5,7.2,2,2.5,5.433,3.933,4,5.7,4,3;0:0,2.5,15,1,21.5,15", // Dock
        "0:0,4,6.5,1,20,6.5;0:0,4,12,1,20,12;0:0,4,17.5,1,20,17.5", // Lines3
        "2:0,7.3,12,2,7.3,13.16,6.36,14.1,5.2,14.1,2,4.04,14.1,3.1,13.16,3.1,12,2,3.1,10.84,4.04,9.9,5.2,9.9,2,6.36,9.9,7.3,10.84,7.3,12,3;2:0,14.1,12,2,14.1,13.16,13.16,14.1,12,14.1,2,10.84,14.1,9.9,13.16,9.9,12,2,9.9,10.84,10.84,9.9,12,9.9,2,13.16,9.9,14.1,10.84,14.1,12,3;2:0,20.9,12,2,20.9,13.16,19.96,14.1,18.8,14.1,2,17.64,14.1,16.7,13.16,16.7,12,2,16.7,10.84,17.64,9.9,18.8,9.9,2,19.96,9.9,20.9,10.84,20.9,12,3", // Ellipsis
        "2:0,14.1,5.2,2,14.1,6.36,13.16,7.3,12,7.3,2,10.84,7.3,9.9,6.36,9.9,5.2,2,9.9,4.04,10.84,3.1,12,3.1,2,13.16,3.1,14.1,4.04,14.1,5.2,3;2:0,14.1,12,2,14.1,13.16,13.16,14.1,12,14.1,2,10.84,14.1,9.9,13.16,9.9,12,2,9.9,10.84,10.84,9.9,12,9.9,2,13.16,9.9,14.1,10.84,14.1,12,3;2:0,14.1,18.8,2,14.1,19.96,13.16,20.9,12,20.9,2,10.84,20.9,9.9,19.96,9.9,18.8,2,9.9,17.64,10.84,16.7,12,16.7,2,13.16,16.7,14.1,17.64,14.1,18.8,3", // EllipsisVertical
        "3:0,17,10.4,2,17,14.045,14.045,17,10.4,17,2,6.755,17,3.8,14.045,3.8,10.4,2,3.8,6.755,6.755,3.8,10.4,3.8,2,14.045,3.8,17,6.755,17,10.4,3;0:0,17,10.4,2,17,14.045,14.045,17,10.4,17,2,6.755,17,3.8,14.045,3.8,10.4,2,3.8,6.755,6.755,3.8,10.4,3.8,2,14.045,3.8,17,6.755,17,10.4,3;0:0,15.2,15.2,1,20.6,20.6", // Search
        "3:0,17,10.4,2,17,14.045,14.045,17,10.4,17,2,6.755,17,3.8,14.045,3.8,10.4,2,3.8,6.755,6.755,3.8,10.4,3.8,2,14.045,3.8,17,6.755,17,10.4,3;0:0,17,10.4,2,17,14.045,14.045,17,10.4,17,2,6.755,17,3.8,14.045,3.8,10.4,2,3.8,6.755,6.755,3.8,10.4,3.8,2,14.045,3.8,17,6.755,17,10.4,3;0:0,15.2,15.2,1,20.6,20.6;0:0,10.4,7.6,1,10.4,13.2;0:0,7.6,10.4,1,13.2,10.4", // ZoomIn
        "3:0,17,10.4,2,17,14.045,14.045,17,10.4,17,2,6.755,17,3.8,14.045,3.8,10.4,2,3.8,6.755,6.755,3.8,10.4,3.8,2,14.045,3.8,17,6.755,17,10.4,3;0:0,17,10.4,2,17,14.045,14.045,17,10.4,17,2,6.755,17,3.8,14.045,3.8,10.4,2,3.8,6.755,6.755,3.8,10.4,3.8,2,14.045,3.8,17,6.755,17,10.4,3;0:0,15.2,15.2,1,20.6,20.6;0:0,7.6,10.4,1,13.2,10.4", // ZoomOut
        "3:0,12,6.4,2,10,4.9,7.4,4.4,3.2,4.7,1,3.2,18.6,2,7.4,18.3,10,18.8,12,20.3,3;0:0,12,6.4,2,10,4.9,7.4,4.4,3.2,4.7,1,3.2,18.6,2,7.4,18.3,10,18.8,12,20.3,3;3:0,12,6.4,2,14,4.9,16.6,4.4,20.8,4.7,1,20.8,18.6,2,16.6,18.3,14,18.8,12,20.3,3;0:0,12,6.4,2,14,4.9,16.6,4.4,20.8,4.7,1,20.8,18.6,2,16.6,18.3,14,18.8,12,20.3,3", // Book
        "3:0,7.5,4.4,1,16.5,4.4,2,18.157,4.4,19.5,5.743,19.5,7.4,1,19.5,18.6,2,19.5,20.257,18.157,21.6,16.5,21.6,1,7.5,21.6,2,5.843,21.6,4.5,20.257,4.5,18.6,1,4.5,7.4,2,4.5,5.743,5.843,4.4,7.5,4.4,3;0:0,7.5,4.4,1,16.5,4.4,2,18.157,4.4,19.5,5.743,19.5,7.4,1,19.5,18.6,2,19.5,20.257,18.157,21.6,16.5,21.6,1,7.5,21.6,2,5.843,21.6,4.5,20.257,4.5,18.6,1,4.5,7.4,2,4.5,5.743,5.843,4.4,7.5,4.4,3;2:0,10,2.4,1,14,2.4,2,14.884,2.4,15.6,3.116,15.6,4,1,15.6,5,2,15.6,5.884,14.884,6.6,14,6.6,1,10,6.6,2,9.116,6.6,8.4,5.884,8.4,5,1,8.4,4,2,8.4,3.116,9.116,2.4,10,2.4,3;0:0,8.4,11,1,15.6,11;0:0,8.4,15.2,1,13.2,15.2", // Clipboard
        "3:0,7.5,2.8,1,13.8,2.8,1,18.8,7.8,1,18.8,19.2,2,18.8,20.3,17.9,21.2,16.8,21.2,1,7.5,21.2,2,6.4,21.2,5.5,20.3,5.5,19.2,1,5.5,4.8,2,5.5,3.7,6.4,2.8,7.5,2.8,3;0:0,7.5,2.8,1,13.8,2.8,1,18.8,7.8,1,18.8,19.2,2,18.8,20.3,17.9,21.2,16.8,21.2,1,7.5,21.2,2,6.4,21.2,5.5,20.3,5.5,19.2,1,5.5,4.8,2,5.5,3.7,6.4,2.8,7.5,2.8,3;0:0,13.8,2.8,1,13.8,6.8,2,13.8,7.35,14.25,7.8,14.8,7.8,1,18.8,7.8;0:0,8.6,12.6,1,15.6,12.6;0:0,8.6,16.6,1,13.4,16.6", // DocText
        "3:0,2.8,7,2,2.8,5.6,3.9,4.5,5.3,4.5,1,9.2,4.5,1,11.4,6.8,1,18.7,6.8,2,20.1,6.8,21.2,7.9,21.2,9.3,1,21.2,17,2,21.2,18.4,20.1,19.5,18.7,19.5,1,5.3,19.5,2,3.9,19.5,2.8,18.4,2.8,17,3;0:0,2.8,7,2,2.8,5.6,3.9,4.5,5.3,4.5,1,9.2,4.5,1,11.4,6.8,1,18.7,6.8,2,20.1,6.8,21.2,7.9,21.2,9.3,1,21.2,17,2,21.2,18.4,20.1,19.5,18.7,19.5,1,5.3,19.5,2,3.9,19.5,2.8,18.4,2.8,17,3", // Folder
        "3:0,2.8,7,2,2.8,5.6,3.9,4.5,5.3,4.5,1,9.2,4.5,1,11.4,6.8,1,18.7,6.8,2,20.1,6.8,21.2,7.9,21.2,9.3,1,21.2,17,2,21.2,18.4,20.1,19.5,18.7,19.5,1,5.3,19.5,2,3.9,19.5,2.8,18.4,2.8,17,3;0:0,2.8,7,2,2.8,5.6,3.9,4.5,5.3,4.5,1,9.2,4.5,1,11.4,6.8,1,18.7,6.8,2,20.1,6.8,21.2,7.9,21.2,9.3,1,21.2,17,2,21.2,18.4,20.1,19.5,18.7,19.5,1,5.3,19.5,2,3.9,19.5,2.8,18.4,2.8,17,3;0:0,12,10.2,1,12,16.4;0:0,8.9,13.3,1,15.1,13.3", // FolderPlus
        "3:0,5.5,6.5,1,6.6,19,2,6.7,20.1,7.6,21,8.7,21,1,15.3,21,2,16.4,21,17.3,20.1,17.4,19,1,18.5,6.5,3;0:0,5.5,6.5,1,6.6,19,2,6.7,20.1,7.6,21,8.7,21,1,15.3,21,2,16.4,21,17.3,20.1,17.4,19,1,18.5,6.5;0:0,3.4,6.5,1,20.6,6.5;0:0,9,6.5,1,9,4.8,2,9,4.1,9.6,3.5,10.3,3.5,1,13.7,3.5,2,14.4,3.5,15,4.1,15,4.8,1,15,6.5;0:0,10.1,10.6,1,10.1,16.8;0:0,13.9,10.6,1,13.9,16.8", // Trash
        "3:0,10.137,5.045,1,10.581,2.505,1,13.419,2.505,1,13.863,5.045,1,15.6,5.765,1,17.71,4.283,1,19.717,6.29,1,18.235,8.4,1,18.955,10.137,1,21.495,10.581,1,21.495,13.419,1,18.955,13.863,1,18.235,15.6,1,19.717,17.71,1,17.71,19.717,1,15.6,18.235,1,13.863,18.955,1,13.419,21.495,1,10.581,21.495,1,10.137,18.955,1,8.4,18.235,1,6.29,19.717,1,4.283,17.71,1,5.765,15.6,1,5.045,13.863,1,2.505,13.419,1,2.505,10.581,1,5.045,10.137,1,5.765,8.4,1,4.283,6.29,1,6.29,4.283,1,8.4,5.765,3;0:0,10.137,5.045,1,10.581,2.505,1,13.419,2.505,1,13.863,5.045,1,15.6,5.765,1,17.71,4.283,1,19.717,6.29,1,18.235,8.4,1,18.955,10.137,1,21.495,10.581,1,21.495,13.419,1,18.955,13.863,1,18.235,15.6,1,19.717,17.71,1,17.71,19.717,1,15.6,18.235,1,13.863,18.955,1,13.419,21.495,1,10.581,21.495,1,10.137,18.955,1,8.4,18.235,1,6.29,19.717,1,4.283,17.71,1,5.765,15.6,1,5.045,13.863,1,2.505,13.419,1,2.505,10.581,1,5.045,10.137,1,5.765,8.4,1,4.283,6.29,1,6.29,4.283,1,8.4,5.765,3;0:0,15.2,12,2,15.2,13.767,13.767,15.2,12,15.2,2,10.233,15.2,8.8,13.767,8.8,12,2,8.8,10.233,10.233,8.8,12,8.8,2,13.767,8.8,15.2,10.233,15.2,12,3", // Gear
        "3:0,5.5,9.8,1,12,4.2,1,18.5,9.8,1,18.5,18.4,2,18.5,19.6,17.6,20.5,16.4,20.5,1,7.6,20.5,2,6.4,20.5,5.5,19.6,5.5,18.4,3;0:0,5.5,10,1,5.5,18.4,2,5.5,19.6,6.4,20.5,7.6,20.5,1,16.4,20.5,2,17.6,20.5,18.5,19.6,18.5,18.4,1,18.5,10;0:0,2.8,11.6,1,12,3.6,1,21.2,11.6;0:0,10,20.5,1,10,15.6,2,10,14.7,10.7,14,11.6,14,1,12.4,14,2,13.3,14,14,14.7,14,15.6,1,14,20.5", // House
        "0:0,5,21.2,1,5,3.4;3:0,5,4.4,2,8.5,2.4,11,6.4,14.5,4.4,2,16.5,3.3,18.5,3.7,19.6,4.4,1,19.6,13,2,18.5,12.3,16.5,11.9,14.5,13,2,11,15,8.5,11,5,13,3;0:0,5,4.4,2,8.5,2.4,11,6.4,14.5,4.4,2,16.5,3.3,18.5,3.7,19.6,4.4,1,19.6,13,2,18.5,12.3,16.5,11.9,14.5,13,2,11,15,8.5,11,5,13,3", // Flag
        "0:0,4.788,14.687,1,8.464,11.01,2,9.714,9.76,11.74,9.76,12.99,11.01,1,12.99,11.01,2,14.24,12.26,14.24,14.286,12.99,15.536,1,9.313,19.212,2,8.063,20.462,6.037,20.462,4.788,19.212,1,4.788,19.212,2,3.538,17.963,3.538,15.937,4.788,14.687,3;0:0,11.01,8.464,1,14.687,4.788,2,15.937,3.538,17.963,3.538,19.212,4.788,1,19.212,4.788,2,20.462,6.037,20.462,8.063,19.212,9.313,1,15.536,12.99,2,14.286,14.24,12.26,14.24,11.01,12.99,1,11.01,12.99,2,9.76,11.74,9.76,9.714,11.01,8.464,3", // Link
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,8.25,13.397,1,10.162,11.485,2,10.811,10.835,11.865,10.835,12.515,11.485,1,12.515,11.485,2,13.165,12.135,13.165,13.189,12.515,13.838,1,10.603,15.75,2,9.953,16.4,8.899,16.4,8.25,15.75,1,8.25,15.75,2,7.6,15.101,7.6,14.047,8.25,13.397,3;0:0,11.485,10.162,1,13.397,8.25,2,14.047,7.6,15.101,7.6,15.75,8.25,1,15.75,8.25,2,16.4,8.899,16.4,9.953,15.75,10.603,1,13.838,12.515,2,13.189,13.165,12.135,13.165,11.485,12.515,1,11.485,12.515,2,10.835,11.865,10.835,10.811,11.485,10.162,3", // LinkCircle
        "3:0,7.5,10.5,1,16.5,10.5,2,18.157,10.5,19.5,11.843,19.5,13.5,1,19.5,18,2,19.5,19.657,18.157,21,16.5,21,1,7.5,21,2,5.843,21,4.5,19.657,4.5,18,1,4.5,13.5,2,4.5,11.843,5.843,10.5,7.5,10.5,3;0:0,7.5,10.5,1,16.5,10.5,2,18.157,10.5,19.5,11.843,19.5,13.5,1,19.5,18,2,19.5,19.657,18.157,21,16.5,21,1,7.5,21,2,5.843,21,4.5,19.657,4.5,18,1,4.5,13.5,2,4.5,11.843,5.843,10.5,7.5,10.5,3;0:0,8,10.5,1,8,7.5,2,8,5.3,9.8,3.5,12,3.5,2,14.2,3.5,16,5.3,16,7.5,1,16,10.5;2:0,13.7,15.6,2,13.7,16.539,12.939,17.3,12,17.3,2,11.061,17.3,10.3,16.539,10.3,15.6,2,10.3,14.661,11.061,13.9,12,13.9,2,12.939,13.9,13.7,14.661,13.7,15.6,3", // Lock
        "3:0,7.5,10.5,1,16.5,10.5,2,18.157,10.5,19.5,11.843,19.5,13.5,1,19.5,18,2,19.5,19.657,18.157,21,16.5,21,1,7.5,21,2,5.843,21,4.5,19.657,4.5,18,1,4.5,13.5,2,4.5,11.843,5.843,10.5,7.5,10.5,3;0:0,7.5,10.5,1,16.5,10.5,2,18.157,10.5,19.5,11.843,19.5,13.5,1,19.5,18,2,19.5,19.657,18.157,21,16.5,21,1,7.5,21,2,5.843,21,4.5,19.657,4.5,18,1,4.5,13.5,2,4.5,11.843,5.843,10.5,7.5,10.5,3;0:0,8,10.5,1,8,7.5,2,8,5.3,9.8,3.5,12,3.5,2,13.8,3.5,15.3,4.7,15.8,6.3;2:0,13.7,15.6,2,13.7,16.539,12.939,17.3,12,17.3,2,11.061,17.3,10.3,16.539,10.3,15.6,2,10.3,14.661,11.061,13.9,12,13.9,2,12.939,13.9,13.7,14.661,13.7,15.6,3", // LockOpen
        "3:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,20.8,12,2,20.8,16.86,16.86,20.8,12,20.8,2,7.14,20.8,3.2,16.86,3.2,12,2,3.2,7.14,7.14,3.2,12,3.2,2,16.86,3.2,20.8,7.14,20.8,12,3;0:0,15.3,9.6,2,15.3,11.423,13.823,12.9,12,12.9,2,10.177,12.9,8.7,11.423,8.7,9.6,2,8.7,7.777,10.177,6.3,12,6.3,2,13.823,6.3,15.3,7.777,15.3,9.6,3;0:0,6.4,18.2,2,7.6,15.9,9.6,14.6,12,14.6,2,14.4,14.6,16.4,15.9,17.6,18.2", // Person
        "3:0,15.1,8,2,15.1,9.712,13.712,11.1,12,11.1,2,10.288,11.1,8.9,9.712,8.9,8,2,8.9,6.288,10.288,4.9,12,4.9,2,13.712,4.9,15.1,6.288,15.1,8,3;0:0,15.1,8,2,15.1,9.712,13.712,11.1,12,11.1,2,10.288,11.1,8.9,9.712,8.9,8,2,8.9,6.288,10.288,4.9,12,4.9,2,13.712,4.9,15.1,6.288,15.1,8,3;3:0,6.4,19.6,2,6.4,16.3,8.9,14,12,14,2,15.1,14,17.6,16.3,17.6,19.6,3;0:0,6.4,19.6,2,6.4,16.3,8.9,14,12,14,2,15.1,14,17.6,16.3,17.6,19.6,3;0:0,7.2,9.8,2,7.2,11.015,6.215,12,5,12,2,3.785,12,2.8,11.015,2.8,9.8,2,2.8,8.585,3.785,7.6,5,7.6,2,6.215,7.6,7.2,8.585,7.2,9.8,3;0:0,21.2,9.8,2,21.2,11.015,20.215,12,19,12,2,17.785,12,16.8,11.015,16.8,9.8,2,16.8,8.585,17.785,7.6,19,7.6,2,20.215,7.6,21.2,8.585,21.2,9.8,3;0:0,1.8,17.6,2,2,15.5,3.3,14.2,5.2,14.1;0:0,22.2,17.6,2,22,15.5,20.7,14.2,18.8,14.1", // People
        "3:0,9.4,2.4,1,14.6,2.4,2,16.257,2.4,17.6,3.743,17.6,5.4,1,17.6,18.6,2,17.6,20.257,16.257,21.6,14.6,21.6,1,9.4,21.6,2,7.743,21.6,6.4,20.257,6.4,18.6,1,6.4,5.4,2,6.4,3.743,7.743,2.4,9.4,2.4,3;0:0,9.4,2.4,1,14.6,2.4,2,16.257,2.4,17.6,3.743,17.6,5.4,1,17.6,18.6,2,17.6,20.257,16.257,21.6,14.6,21.6,1,9.4,21.6,2,7.743,21.6,6.4,20.257,6.4,18.6,1,6.4,5.4,2,6.4,3.743,7.743,2.4,9.4,2.4,3;0:0,10.4,18.4,1,13.6,18.4", // Phone
        "2:0,4.7,12,1,6.3,12,2,7.018,12,7.6,12.582,7.6,13.3,1,7.6,19.3,2,7.6,20.018,7.018,20.6,6.3,20.6,1,4.7,20.6,2,3.982,20.6,3.4,20.018,3.4,19.3,1,3.4,13.3,2,3.4,12.582,3.982,12,4.7,12,3;2:0,11.2,7,1,12.8,7,2,13.518,7,14.1,7.582,14.1,8.3,1,14.1,19.3,2,14.1,20.018,13.518,20.6,12.8,20.6,1,11.2,20.6,2,10.482,20.6,9.9,20.018,9.9,19.3,1,9.9,8.3,2,9.9,7.582,10.482,7,11.2,7,3;2:0,17.7,3.4,1,19.3,3.4,2,20.018,3.4,20.6,3.982,20.6,4.7,1,20.6,19.3,2,20.6,20.018,20.018,20.6,19.3,20.6,1,17.7,20.6,2,16.982,20.6,16.4,20.018,16.4,19.3,1,16.4,4.7,2,16.4,3.982,16.982,3.4,17.7,3.4,3", // Chart
        "3:0,2.4,12,2,4.6,7.7,8,5.4,12,5.4,2,16,5.4,19.4,7.7,21.6,12,2,19.4,16.3,16,18.6,12,18.6,2,8,18.6,4.6,16.3,2.4,12,3;0:0,2.4,12,2,4.6,7.7,8,5.4,12,5.4,2,16,5.4,19.4,7.7,21.6,12,2,19.4,16.3,16,18.6,12,18.6,2,8,18.6,4.6,16.3,2.4,12,3;2:0,15.2,12,2,15.2,13.767,13.767,15.2,12,15.2,2,10.233,15.2,8.8,13.767,8.8,12,2,8.8,10.233,10.233,8.8,12,8.8,2,13.767,8.8,15.2,10.233,15.2,12,3", // Eye
        "0:0,2.4,12,2,4.6,7.7,8,5.4,12,5.4,2,16,5.4,19.4,7.7,21.6,12,2,19.4,16.3,16,18.6,12,18.6,2,8,18.6,4.6,16.3,2.4,12,3;2:0,15.2,12,2,15.2,13.767,13.767,15.2,12,15.2,2,10.233,15.2,8.8,13.767,8.8,12,2,8.8,10.233,10.233,8.8,12,8.8,2,13.767,8.8,15.2,10.233,15.2,12,3;5:0,4.4,2.8,1,19.6,21.2;0:0,4.8,4.2,1,19.2,19.8", // EyeSlash
        "2:0,21.2,12,2,21.2,14.651,19.051,16.8,16.4,16.8,2,13.749,16.8,11.6,14.651,11.6,12,2,11.6,9.349,13.749,7.2,16.4,7.2,2,19.051,7.2,21.2,9.349,21.2,12,3;0:0,2.4,7.4,1,9.4,7.4;0:0,1.6,12,1,9.4,12;0:0,3.2,16.6,1,9.4,16.6", // MotionBlur
        "3:0,14.4,4.5,1,18,4.5,2,19.66,4.5,21,5.84,21,7.5,1,21,16.5,2,21,18.16,19.66,19.5,18,19.5,1,14.4,19.5,3;0:0,18,4.5,1,6,4.5,2,4.343,4.5,3,5.843,3,7.5,1,3,16.5,2,3,18.157,4.343,19.5,6,19.5,1,18,19.5,2,19.657,19.5,21,18.157,21,16.5,1,21,7.5,2,21,5.843,19.657,4.5,18,4.5,3;0:0,14.4,4.5,1,14.4,19.5", // SidebarRight
    ]
}
