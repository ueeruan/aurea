// Peças da interface de Edição (StudioView.swift e StudioTimeline.swift): os
// ícones desenhados, o ímã, a onda do áudio e as telas Filtros e Ajustar.
// Par do StudioTimelineParts.kt, do EditToolIcons.kt e do ColorToolsPanels.kt.
import SwiftUI
import UIKit

/// "mm:ss" do quadro (o relógio da barra de reprodução).
func editClock(_ frame: Int64, _ fps: Double) -> String {
    let seconds = Int(Double(max(0, frame)) / max(fps, 1))
    return String(format: "%02d:%02d", seconds / 60, seconds % 60)
}

enum EditIcon: Hashable {
    case select, ripple, roll, razor, slip, slide, snap, markIn
    case markOut, lift, extract, razorAll, addVideo, addAudio, clearTracks, placeEnd
    case placeInsert, placeOverwrite, back, chevronDown, more, export, play, pause
    case undo, redo, fullscreen, fullscreenExit, plus, close, start, lock
    case unlock, eye, eyeOff, speaker, muted, text, font, captions
    case effects, overlay, filters, adjust, crop, background, shapes, sequence
    case presets, music, voice, waveform, speed, delete, mask, replace
    case cutout, freeze, track, mainTrack, pencil, transform, duplicate, opacity
    case draw, vector, shapeEdit, cube
    // 1.1.5: ícones da Edição (os mesmos traços de EditToolIcons.kt).
    case moveUp, moveDown, cutHead, cutTail, splitHere, moveHere, stretchHere, groupLayers
    case ungroup, enterGroup, grid, marker, save, particles, framePrev, frameNext
    case nullObject, cameraView, interpolate, blend, fade, link, motionBlur, handle
    case curve, reset, media, textMotion, keyboard, paste, check, chevronEnd

    var filled: Bool { self == .select || self == .play || self == .pause || self == .framePrev || self == .frameNext }
    var paths: [Path] { Self.geometry[self] ?? [] }

    // Same 24-point artwork as Android's EditToolIcons.kt. Build each path once.
    private static let geometry: [EditIcon: [Path]] = {
        let strokes: [EditIcon: [[CGFloat]]] = [
            .select: [[6, 3, 19, 13, 13, 14, 16, 20, 13, 22, 10, 16, 6, 20, 6, 3]],
            .ripple: [[9, 4, 5, 4, 3, 6, 3, 18, 5, 20, 9, 20], [8, 12, 21, 12], [16, 7, 21, 12, 16, 17]],
            .roll: [[3, 5, 6, 5, 6, 19, 3, 19], [21, 5, 18, 5, 18, 19, 21, 19], [12, 5, 12, 19], [9, 9, 6, 12, 9, 15], [15, 9, 18, 12, 15, 15]],
            .razor: [[4, 4, 8, 3, 10, 6, 8, 9, 4, 8, 4, 4], [4, 16, 8, 15, 10, 18, 8, 21, 4, 20, 4, 16], [9, 8, 21, 19], [9, 16, 21, 5]],
            .slip: [[6, 5, 3, 5, 3, 19, 6, 19], [18, 5, 21, 5, 21, 19, 18, 19], [7, 12, 17, 12], [10, 9, 7, 12, 10, 15], [14, 9, 17, 12, 14, 15]],
            .slide: [[8, 4, 16, 4, 18, 6, 18, 11, 16, 13, 8, 13, 6, 11, 6, 6, 8, 4], [3, 19, 21, 19], [6, 16, 3, 19, 6, 22], [18, 16, 21, 19, 18, 22]],
            .snap: [[4, 4, 9, 4, 9, 13, 12, 16, 15, 13, 15, 4, 20, 4, 20, 14, 17, 19, 12, 21, 7, 19, 4, 14, 4, 4], [4, 8, 9, 8], [15, 8, 20, 8]],
            .markIn: [[15, 4, 9, 4, 7, 6, 7, 18, 9, 20, 15, 20], [10, 12, 20, 12], [16, 8, 20, 12, 16, 16]],
            .markOut: [[9, 4, 15, 4, 17, 6, 17, 18, 15, 20, 9, 20], [4, 12, 14, 12], [8, 8, 4, 12, 8, 16]],
            .lift: [[12, 15, 12, 4], [8, 8, 12, 4, 16, 8], [3, 17, 3, 20, 8, 20], [21, 17, 21, 20, 16, 20]],
            .extract: [[12, 14, 12, 3], [8, 7, 12, 3, 16, 7], [3, 19, 9, 19], [6, 16, 9, 19, 6, 22], [21, 19, 15, 19], [18, 16, 15, 19, 18, 22]],
            .razorAll: [[3, 5, 9, 5], [15, 5, 21, 5], [3, 12, 9, 12], [15, 12, 21, 12], [3, 19, 9, 19], [15, 19, 21, 19], [12, 3, 12, 21]],
            .addVideo: [[4, 7, 12, 7, 14, 9, 14, 15, 12, 17, 3, 17, 3, 8, 4, 7], [19, 9, 19, 15], [16, 12, 22, 12]],
            .addAudio: [[3, 10, 3, 14], [6, 7, 6, 17], [9, 9, 9, 15], [12, 11, 12, 13], [19, 9, 19, 15], [16, 12, 22, 12]],
            .clearTracks: [[4, 6, 20, 6], [9, 6, 9, 3, 15, 3, 15, 6], [6, 6, 7, 19, 9, 21, 15, 21, 17, 19, 18, 6]],
            .placeEnd: [[3, 12, 15, 12], [11, 8, 15, 12, 11, 16], [19, 5, 21, 5, 21, 19, 19, 19]],
            .placeInsert: [[3, 20, 8, 20], [16, 20, 21, 20], [12, 3, 12, 17], [8, 13, 12, 17, 16, 13]],
            .placeOverwrite: [[12, 3, 12, 12], [8, 8, 12, 12, 16, 8], [4, 16, 20, 16, 21, 17, 21, 20, 20, 21, 4, 21, 3, 20, 3, 17, 4, 16]],
            .back: [[12, 5, 5, 12, 12, 19], [5, 12, 20, 12]],
            .chevronDown: [[5, 9, 12, 16, 19, 9]],
            .more: [[3, 12, 5, 10, 7, 12, 5, 14, 3, 12], [10, 12, 12, 10, 14, 12, 12, 14, 10, 12], [17, 12, 19, 10, 21, 12, 19, 14, 17, 12]],
            .export: [[5, 12, 5, 19, 7, 21, 17, 21, 19, 19, 19, 12], [12, 15, 12, 3], [7, 8, 12, 3, 17, 8]],
            .play: [[8, 4, 20, 12, 8, 20, 6, 19, 6, 5, 8, 4]],
            .pause: [[5, 4, 8, 4, 9, 5, 9, 19, 8, 20, 5, 20, 4, 19, 4, 5, 5, 4], [16, 4, 19, 4, 20, 5, 20, 19, 19, 20, 16, 20, 15, 19, 15, 5, 16, 4]],
            .undo: [[8, 5, 3, 10, 8, 15], [3, 10, 16, 10, 20, 14, 20, 19]],
            .redo: [[16, 5, 21, 10, 16, 15], [21, 10, 8, 10, 4, 14, 4, 19]],
            .fullscreen: [[4, 9, 4, 4, 9, 4], [15, 4, 20, 4, 20, 9], [20, 15, 20, 20, 15, 20], [9, 20, 4, 20, 4, 15]],
            .fullscreenExit: [[4, 9, 9, 9, 9, 4], [15, 4, 15, 9, 20, 9], [20, 15, 15, 15, 15, 20], [9, 20, 9, 15, 4, 15]],
            .plus: [[12, 4, 12, 20], [4, 12, 20, 12]],
            .close: [[6, 6, 18, 18], [18, 6, 6, 18]],
            .start: [[5, 5, 5, 19], [19, 5, 9, 12, 19, 19, 19, 5]],
            .lock: [[6, 11, 18, 11, 20, 13, 20, 19, 18, 21, 6, 21, 4, 19, 4, 13, 6, 11], [8, 11, 8, 7, 10, 4, 14, 4, 16, 7, 16, 11], [12, 15, 12, 17]],
            .unlock: [[6, 11, 18, 11, 20, 13, 20, 19, 18, 21, 6, 21, 4, 19, 4, 13, 6, 11], [8, 11, 8, 7, 10, 4, 14, 4, 16, 7], [12, 15, 12, 17]],
            .eye: [[2, 12, 7, 7, 12, 5, 17, 7, 22, 12, 17, 17, 12, 19, 7, 17, 2, 12], [9, 12, 12, 9, 15, 12, 12, 15, 9, 12]],
            .eyeOff: [[2, 12, 7, 7, 12, 5, 17, 7, 22, 12, 17, 17, 12, 19, 7, 17, 2, 12], [4, 3, 20, 21]],
            .speaker: [[3, 9, 6, 9, 11, 5, 11, 19, 6, 15, 3, 15, 3, 9], [15, 9, 17, 12, 15, 15], [18, 6, 21, 9, 21, 15, 18, 18]],
            .muted: [[3, 9, 6, 9, 11, 5, 11, 19, 6, 15, 3, 15, 3, 9], [15, 9, 21, 15], [21, 9, 15, 15]],
            .text: [[4, 7, 4, 5, 20, 5, 20, 7], [12, 5, 12, 19], [9, 19, 15, 19]],
            .font: [[3, 19, 9, 5, 15, 19], [5, 14, 13, 14], [21, 12, 17, 12, 16, 15, 16, 17, 18, 19, 21, 19, 21, 12]],
            .captions: [[4, 5, 20, 5, 22, 7, 22, 16, 20, 18, 10, 18, 6, 21, 6, 18, 4, 18, 2, 16, 2, 7, 4, 5], [6, 10, 11, 10], [14, 10, 18, 10], [6, 14, 18, 14]],
            .effects: [[12, 2, 14.5, 9.5, 22, 12, 14.5, 14.5, 12, 22, 9.5, 14.5, 2, 12, 9.5, 9.5, 12, 2], [19, 3, 19, 7], [17, 5, 21, 5]],
            .overlay: [[5, 9, 15, 9, 17, 11, 17, 19, 15, 21, 5, 21, 3, 19, 3, 11, 5, 9], [8, 6, 8, 5, 10, 3, 19, 3, 21, 5, 21, 14, 20, 15]],
            .filters: [[12, 3, 16, 7, 12, 11, 8, 7, 12, 3], [7, 11, 11, 15, 7, 19, 3, 15, 7, 11], [17, 11, 21, 15, 17, 19, 13, 15, 17, 11]],
            .adjust: [[3, 6, 10, 6], [14, 6, 21, 6], [10, 6, 12, 4, 14, 6, 12, 8, 10, 6], [3, 12, 6, 12], [10, 12, 21, 12], [6, 12, 8, 10, 10, 12, 8, 14, 6, 12], [3, 18, 14, 18], [18, 18, 21, 18], [14, 18, 16, 16, 18, 18, 16, 20, 14, 18]],
            .crop: [[7, 3, 7, 16, 9, 18, 21, 18], [3, 7, 15, 7, 17, 9, 17, 21]],
            .background: [[12, 3, 21, 12, 14, 19, 10, 19, 3, 12, 12, 3], [3, 12, 21, 12], [21, 15, 19, 19, 20, 21, 22, 21, 23, 19, 21, 15]],
            .shapes: [[5, 4, 15, 4, 17, 6, 17, 10], [9, 18, 5, 18, 3, 16, 3, 6, 5, 4], [16, 10, 22, 14, 20, 21, 12, 21, 10, 14, 16, 10]],
            .sequence: [[4, 5, 16, 5, 18, 7, 18, 15, 16, 17, 4, 17, 2, 15, 2, 7, 4, 5], [7, 20, 20, 20, 22, 18, 22, 9], [8, 8, 13, 11, 8, 14, 8, 8]],
            .presets: [[5, 3, 19, 3, 21, 5, 21, 19, 19, 21, 5, 21, 3, 19, 3, 5, 5, 3], [12, 6, 14, 10, 18, 12, 14, 14, 12, 18, 10, 14, 6, 12, 10, 10, 12, 6]],
            .music: [[9, 17, 9, 5, 20, 3, 20, 14], [9, 15, 6, 14, 3, 16, 3, 19, 6, 20, 9, 18, 9, 15], [20, 12, 17, 11, 14, 13, 14, 16, 17, 17, 20, 15, 20, 12], [9, 9, 20, 7]],
            .voice: [[10, 3, 14, 3, 16, 5, 16, 12, 14, 14, 10, 14, 8, 12, 8, 5, 10, 3], [5, 11, 5, 14, 9, 18, 15, 18, 19, 14, 19, 11], [12, 18, 12, 21], [8, 21, 16, 21]],
            .waveform: [[2, 12, 5, 12, 7, 7, 10, 18, 13, 4, 16, 20, 18, 12, 22, 12]],
            .speed: [[4, 18, 3, 14, 5, 8, 9, 4, 15, 4, 19, 8, 21, 14, 20, 18, 4, 18], [10, 14, 16, 8]],
            .delete: [[4, 6, 20, 6], [8, 6, 9, 3, 15, 3, 16, 6], [6, 6, 7, 19, 9, 21, 15, 21, 17, 19, 18, 6], [10, 10, 10, 16], [14, 10, 14, 16]],
            .mask: [[5, 3, 19, 3, 21, 5, 21, 19, 19, 21, 5, 21, 3, 19, 3, 5, 5, 3], [9, 9, 15, 9, 15, 15, 9, 15, 9, 9], [3, 13, 8, 8], [4, 20, 9, 15], [13, 21, 21, 13]],
            .replace: [[4, 10, 4, 7, 7, 4, 19, 4], [15, 1, 19, 4, 15, 8], [20, 14, 20, 17, 17, 20, 5, 20], [9, 16, 5, 20, 9, 23]],
            .cutout: [[3, 8, 3, 4, 7, 4], [17, 4, 21, 4, 21, 8], [21, 16, 21, 20, 17, 20], [7, 20, 3, 20, 3, 16], [9, 15, 9, 12, 12, 8, 15, 12, 15, 15, 12, 17, 9, 15]],
            .freeze: [[12, 2, 12, 22], [3, 7, 21, 17], [3, 17, 21, 7], [9, 4, 12, 7, 15, 4], [9, 20, 12, 17, 15, 20], [4, 10, 8, 10, 7, 6], [20, 14, 16, 14, 17, 18], [4, 14, 8, 14, 7, 18], [20, 10, 16, 10, 17, 6]],
            .track: [[3, 8, 3, 3, 8, 3], [16, 3, 21, 3, 21, 8], [21, 16, 21, 21, 16, 21], [8, 21, 3, 21, 3, 16], [7, 12, 12, 7, 17, 12, 12, 17, 7, 12]],
            .mainTrack: [[3, 5, 21, 5], [3, 10, 12, 10, 14, 12, 14, 17, 12, 19, 3, 19, 3, 10], [18, 14, 22, 14], [20, 12, 22, 14, 20, 16]],
            .pencil: [[4, 15, 15, 4, 17, 3, 21, 7, 20, 9, 9, 20, 3, 21, 4, 15], [14, 5, 19, 10]],
            .transform: [[12, 2, 12, 22], [2, 12, 22, 12], [9, 5, 12, 2, 15, 5], [9, 19, 12, 22, 15, 19], [5, 9, 2, 12, 5, 15], [19, 9, 22, 12, 19, 15]],
            .duplicate: [[8, 9, 19, 9, 21, 11, 21, 19, 19, 21, 8, 21, 6, 19, 6, 11, 8, 9], [3, 15, 3, 5, 5, 3, 16, 3, 18, 5], [13.5, 12, 13.5, 18], [10.5, 15, 16.5, 15]],
            .opacity: [[12, 3, 17, 5, 21, 10, 21, 14, 17, 19, 12, 21, 7, 19, 3, 14, 3, 10, 7, 5, 12, 3, 12, 21], [6, 15, 12, 9], [5, 10, 10, 5], [9, 19, 12, 16]],
            .draw: [[3, 16, 7, 5, 10, 4, 10, 9, 6, 17, 8, 20, 14, 14, 16, 13, 17, 16, 16, 19, 18, 20, 22, 17]],
            .vector: [[5, 19, 11, 6, 19, 13], [3, 19, 5, 17, 7, 19, 5, 21, 3, 19], [9, 6, 11, 4, 13, 6, 11, 8, 9, 6], [17, 13, 19, 11, 21, 13, 19, 15, 17, 13]],
            .shapeEdit: [[5, 4, 17, 4, 19, 6, 19, 11, 17, 13, 5, 13, 3, 11, 3, 6, 5, 4], [3, 19, 10, 19], [14, 19, 21, 19], [10, 19, 12, 17, 14, 19, 12, 21, 10, 19]],
            .cube: [[12, 2, 21, 7, 21, 17, 12, 22, 3, 17, 3, 7, 12, 2], [3, 7, 12, 12, 21, 7], [12, 12, 12, 22]],
            .moveUp: [[12, 20, 12, 5], [6, 11, 12, 5, 18, 11]],
            .moveDown: [[12, 4, 12, 19], [6, 13, 12, 19, 18, 13]],
            .cutHead: [[8, 3, 8, 21], [8, 7, 19, 7, 21, 9, 21, 15, 19, 17, 8, 17], [3, 7, 5, 7], [3, 17, 5, 17]],
            .cutTail: [[16, 3, 16, 21], [16, 7, 5, 7, 3, 9, 3, 15, 5, 17, 16, 17], [19, 7, 21, 7], [19, 17, 21, 17]],
            .splitHere: [[12, 2, 12, 22], [9, 7, 3, 7, 3, 17, 9, 17], [15, 7, 21, 7, 21, 17, 15, 17]],
            .moveHere: [[12, 3, 12, 21], [2, 12, 9, 12], [6, 9, 9, 12, 6, 15], [15, 8, 21, 8, 21, 16, 15, 16, 15, 8]],
            .stretchHere: [[20, 3, 20, 21], [3, 8, 3, 16], [3, 12, 16, 12], [13, 9, 16, 12, 13, 15]],
            .groupLayers: [[3, 6, 3, 3, 6, 3], [18, 3, 21, 3, 21, 6], [21, 18, 21, 21, 18, 21], [6, 21, 3, 21, 3, 18], [7, 7, 14, 7, 14, 14, 7, 14, 7, 7], [17, 10, 17, 17, 10, 17]],
            .ungroup: [[3, 4, 11, 4, 11, 11, 3, 11, 3, 4], [13, 13, 21, 13, 21, 20, 13, 20, 13, 13], [15, 9, 19, 5], [15, 5, 19, 5, 19, 9]],
            .enterGroup: [[11, 4, 19, 4, 21, 6, 21, 18, 19, 20, 11, 20], [3, 12, 15, 12], [11, 8, 15, 12, 11, 16]],
            .grid: [[3, 3, 21, 3, 21, 21, 3, 21, 3, 3], [9, 3, 9, 21], [15, 3, 15, 21], [3, 9, 21, 9], [3, 15, 21, 15]],
            .marker: [[5, 3, 19, 3, 19, 15, 12, 21, 5, 15, 5, 3], [12, 7, 12, 14], [8.5, 10.5, 15.5, 10.5]],
            .save: [[4, 14, 4, 19, 6, 21, 18, 21, 20, 19, 20, 14], [12, 3, 12, 15], [7, 10, 12, 15, 17, 10]],
            .particles: [[12, 8, 16, 12, 12, 16, 8, 12, 12, 8], [4, 5, 6, 5], [17, 3, 19, 5], [20, 14, 21, 16], [4, 17, 7, 19], [14, 21, 16, 20], [10, 3, 11, 3]],
            .framePrev: [[17, 5, 17, 19, 7, 12, 17, 5]],
            .frameNext: [[7, 5, 17, 12, 7, 19, 7, 5]],
            .nullObject: [[9, 6, 15, 6, 18, 9, 18, 15, 15, 18, 9, 18, 6, 15, 6, 9, 9, 6], [3, 3, 5, 3, 5, 5, 3, 5, 3, 3], [19, 3, 21, 3, 21, 5, 19, 5, 19, 3], [3, 19, 5, 19, 5, 21, 3, 21, 3, 19], [19, 19, 21, 19, 21, 21, 19, 21, 19, 19]],
            .cameraView: [[3, 7, 15, 7, 15, 17, 3, 17, 3, 7], [15, 11, 21, 7, 21, 17, 15, 13]],
            .interpolate: [[3, 6, 8, 6, 8, 18, 3, 18, 3, 6], [16, 6, 21, 6, 21, 18, 16, 18, 16, 6], [12, 7, 12, 9], [12, 11, 12, 13], [12, 15, 12, 17]],
            .blend: [[3, 8, 8, 4, 14, 6, 16, 12, 13, 17, 7, 18, 3, 14, 3, 8], [9, 10, 13, 6, 19, 7, 21, 13, 18, 19, 12, 20, 8, 16, 9, 10]],
            .fade: [[3, 18, 10, 6, 14, 6, 21, 18], [3, 21, 21, 21]],
            .link: [[9, 15, 15, 9], [11, 6, 14, 3, 18, 3, 21, 6, 21, 10, 18, 13], [13, 18, 10, 21, 6, 21, 3, 18, 3, 14, 6, 11]],
            .motionBlur: [[14, 6, 18, 7, 20, 11, 18, 15, 14, 17, 10, 15, 9, 11, 10, 7, 14, 6], [2, 8, 6, 8], [1, 12, 6, 12], [2, 16, 6, 16]],
            .handle: [[5, 8, 19, 8], [5, 12, 19, 12], [5, 16, 19, 16]],
            .curve: [[3, 20, 10, 18, 14, 6, 21, 4]],
            .reset: [[5, 5, 5, 10, 10, 10], [5, 10, 8, 6, 12, 5, 17, 7, 19, 12, 17, 17, 12, 19, 7, 17]],
            .textMotion: [[20, 8, 17, 19], [19, 11, 17, 8, 14, 8, 11, 11, 10, 15, 11, 18, 13, 19, 16, 17, 18, 14], [3, 9, 8, 9], [2, 13, 6, 13], [3, 17, 6, 17]],
            .keyboard: [[2, 6, 22, 6, 22, 18, 2, 18, 2, 6], [6, 10, 7, 10], [10, 10, 11, 10], [14, 10, 15, 10], [18, 10, 18.5, 10], [8, 14.5, 16, 14.5]],
            .paste: [[8, 4, 5, 4, 5, 21, 19, 21, 19, 4, 16, 4], [8, 2.5, 16, 2.5, 16, 6, 8, 6, 8, 2.5], [12, 10, 12, 17], [9, 14, 12, 17, 15, 14]],
            .check: [[4, 12.5, 10, 18, 20, 6]],
            .chevronEnd: [[9, 5, 16, 12, 9, 19]],
            .media: [[3, 5, 21, 5, 21, 19, 3, 19, 3, 5], [3, 16, 9, 10, 14, 15, 17, 12, 21, 16], [15, 8, 17, 8, 17, 10, 15, 10, 15, 8]],
        ]
        var paths: [EditIcon: [Path]] = [:]
        for (icon, segments) in strokes {
            paths[icon] = segments.map { points in
                var path = Path()
                path.move(to: CGPoint(x: points[0], y: points[1]))
                for i in stride(from: 2, to: points.count, by: 2) {
                    path.addLine(to: CGPoint(x: points[i], y: points[i + 1]))
                }
                if icon.filled { path.closeSubpath() }
                return path
            }
        }
        return paths
    }()
}

struct EditToolIcon: View {
    let icon: EditIcon
    var color: Color = AureaColors.text
    var size: CGFloat = 22

    var body: some View {
        Canvas { context, canvasSize in
            let k = canvasSize.width / 24
            var scaled = context
            scaled.scaleBy(x: k, y: k)
            for path in icon.paths {
                if icon.filled { scaled.fill(path, with: .color(color)) }
                else { scaled.stroke(path, with: .color(color), style: StrokeStyle(lineWidth: UiV2.shared.ligada ? AureaIconStyle.lineBold : 1.7, lineCap: .round, lineJoin: .round)) }
            }
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

func firstEditIndex(_ count: Int, matching: (Int) -> Bool) -> Int {
    var low = 0, high = count
    while low < high {
        let middle = low + (high - low) / 2
        if matching(middle) { high = middle } else { low = middle + 1 }
    }
    return low
}

/// Indexes boundaries once per drag, with the original priority for equidistant targets.
struct EditSnapTargets {
    private let ordered: [Int64]

    init(_ targets: [Int32]) {
        ordered = targets.enumerated().map { (Int64($0.element) << 32) | Int64($0.offset) }.sorted()
    }

    func closest(_ frame: Int32, reach: CGFloat) -> Int32 {
        let upper = lowerBound(frame)
        let lower = upper - 1
        let before = lower >= 0 ? frameAt(lower) : frame
        let after = upper < ordered.count ? frameAt(upper) : frame
        let leftDistance = lower >= 0 ? Int64(frame) - Int64(before) : Int64.max
        let rightDistance = upper < ordered.count ? Int64(after) - Int64(frame) : Int64.max
        let distance = min(leftDistance, rightDistance)
        guard distance != Int64.max, CGFloat(distance) < reach else { return frame }
        if leftDistance < rightDistance { return before }
        if rightDistance < leftDistance { return after }
        let leftOrder = UInt32(truncatingIfNeeded: ordered[lowerBound(before)])
        let rightOrder = UInt32(truncatingIfNeeded: ordered[upper])
        return leftOrder < rightOrder ? before : after
    }

    private func frameAt(_ index: Int) -> Int32 { Int32(truncatingIfNeeded: ordered[index] >> 32) }
    private func lowerBound(_ frame: Int32) -> Int { firstEditIndex(ordered.count) { frameAt($0) >= frame } }
}

/// Janelas da onda por corte. O motor só é consultado quando a vista sai da
/// janela guardada, o degrau de zoom muda, o corte muda de lugar ou chega
/// pedaço novo da onda: tocando, o quadro só lê números daqui.
@MainActor final class EditWaveCache {
    struct Wave {
        let first: Int64
        let data: [UInt8]
        func at(_ k: Int64) -> Int { k < first || k >= first + Int64(data.count) ? 0 : Int(data[Int(k - first)]) }
    }

    private struct Entry {
        let fpb: Double, generation: UInt32, start: Int32, end: Int32, offset: Int32
        let w0: Int64, w1: Int64
        let wave: Wave?
    }

    private static let capacity = 4096
    private var entries: [Int64: Entry] = [:]

    func get(_ model: AureaModel, clip: LayerItem, fpb: Double, generation: UInt32, first: Int64, last: Int64) -> Wave? {
        guard last - first + 1 <= Int64(Self.capacity) else { return nil }
        if let e = entries[clip.id], e.fpb == fpb, e.generation == generation, e.start == clip.startFrame,
           e.end == clip.endFrame, e.offset == clip.offsetFrames, first >= e.w0, last < e.w1 {
            return e.wave
        }
        let win = WaveGrid.window(first: first, last: last, max: Self.capacity)
        let n = Int(max(0, min(Int64(Self.capacity), win.1 - win.0)))
        var wave: Wave?
        if n > 0, let got = model.engine.waveform(forLayer: clip.id, startFrame: Double(win.0) * fpb,
                                                   framesPerBucket: fpb, count: UInt32(n)), !got.isEmpty {
            wave = Wave(first: win.0, data: [UInt8](got.prefix(n)))
        }
        if entries.count > 64 { entries.removeAll() }
        entries[clip.id] = Entry(fpb: fpb, generation: generation, start: clip.startFrame, end: clip.endFrame,
                                 offset: clip.offsetFrames, w0: win.0, w1: win.0 + Int64(n), wave: wave)
        return wave
    }
}

/// Um corte da trilha principal: o trecho que sai e o que entra.
struct EditCut: Identifiable {
    let outgoing: Int64
    let incoming: Int64
    var id: String { "\(outgoing)-\(incoming)" }
}

// =============================================================================
//  FILTROS e AJUSTAR do modo de edição (0.3.0) — par do ColorToolsPanels.kt.
//  Cada um tem a sua tela (antes Efeitos, Filtros e Ajustar abriam o mesmo
//  editor). Os dois mexem na "Correção de cor" do motor (aurea.color.grade),
//  cada um numa instância própria (papel 1 = Filtro, 2 = Ajustar).
// =============================================================================
enum GradeParam {
    static let log: UInt32 = 0, temperature: UInt32 = 1, tint: UInt32 = 2, exposure: UInt32 = 3, contrast: UInt32 = 4
    static let pivot: UInt32 = 5, highlights: UInt32 = 6, shadows: UInt32 = 7, whites: UInt32 = 8, blacks: UInt32 = 9
    static let brightness: UInt32 = 10, saturation: UInt32 = 11, vibrance: UInt32 = 12
    static let lift: UInt32 = 13, liftLuma: UInt32 = 14, gamma: UInt32 = 15, gammaLuma: UInt32 = 16
    static let gain: UInt32 = 17, gainLuma: UInt32 = 18, offset: UInt32 = 19, offsetLuma: UInt32 = 20
    static let curves: UInt32 = 21, hueCurves: UInt32 = 22, hsl: UInt32 = 23
    static let qualifier: UInt32 = 47, qHue: UInt32 = 48, qWidth: UInt32 = 49, qSoft: UInt32 = 54, qInvert: UInt32 = 55, qShow: UInt32 = 56
    static let qHueShift: UInt32 = 57, qSat: UInt32 = 58, qExposure: UInt32 = 59
    static let fade: UInt32 = 60, shadowTint: UInt32 = 61, highlightTint: UInt32 = 62, tintBalance: UInt32 = 63
    static let sharpen: UInt32 = 64, vignette: UInt32 = 65, grain: UInt32 = 68, lutIntensity: UInt32 = 71, mix: UInt32 = 76, look: UInt32 = 78
}

private let gradeLookKeys = ["look_cinema", "look_warm", "look_cool", "look_vintage", "look_mono", "look_noir", "look_vivid",
                             "look_faded", "look_sunset", "look_teal", "look_film", "look_anime", "look_matte"]

struct GradeScopes {
    let columns: Int
    let histogram: [UInt32]
    let waveform: [UInt16]
    let parade: [UInt16]
    let vectorscope: [UInt16]
}

extension AureaModel {
    /// A Correção de cor com o papel `role` na camada escolhida (criada na primeira vez).
    func colorGrade(role: UInt32) -> UInt32? {
        guard let layer = primarySelection else { return nil }
        let id = engine.ensureColorGrade(forLayer: layer, role: role)
        guard id >= 0 else { return nil }
        refreshSelectedLayer()
        loadParams(layerId: layer, effectId: UInt32(id))
        return UInt32(id)
    }
    func gradeParam(_ index: UInt32) -> EffectParamItem? { effectParams.first { $0.index == index } }
    /// Um componente (o mesmo contrato do EffectsView: animado → chave no cabeçote).
    func writeGrade(_ effect: UInt32, index: UInt32, component: Int = 0, value: Float) {
        guard value.isFinite, let layer = primarySelection, let param = gradeParam(index) else { return }
        let count = fxComponentCount(Int(param.type))
        if param.animated {
            engine.keyParameter(layer, property: 31, effect: effect, param: index * 4 + UInt32(component), time: localPlayhead, value: value)
        } else if count <= 1 {
            engine.setEffect(effect, forLayer: layer, paramIndex: index, value: value)
        } else {
            var v = Array((param.value + [0, 0, 0, 1]).prefix(4)); v[component] = value
            engine.setEffectColor(effect, forLayer: layer, paramIndex: index, r: v[0], g: v[1], b: v[2], a: v[3])
        }
        commitPendingCommands(); loadParams(layerId: layer, effectId: effect)
    }
    /// O ponto inteiro (roda de cor) num comando só.
    func writeGradePoint(_ effect: UInt32, index: UInt32, x: Float, y: Float) {
        guard x.isFinite, y.isFinite, let layer = primarySelection, let param = gradeParam(index) else { return }
        if param.animated {
            engine.keyParameter(layer, property: 31, effect: effect, param: index * 4, time: localPlayhead, value: x)
            engine.keyParameter(layer, property: 31, effect: effect, param: index * 4 + 1, time: localPlayhead, value: y)
        } else {
            let v = Array((param.value + [0, 0, 0, 1]).prefix(4))
            engine.setEffectColor(effect, forLayer: layer, paramIndex: index, r: x, g: y, b: v[2], a: v[3])
        }
        commitPendingCommands(); loadParams(layerId: layer, effectId: effect)
    }
    func applyColorLook(_ look: Int32, effect: UInt32) {
        guard let layer = primarySelection else { return }
        if engine.applyColorLook(look, effect: effect, forLayer: layer) { refreshModel(force: true); loadParams(layerId: layer, effectId: effect) }
    }
    func resetColorGrade(effect: UInt32) {
        guard let layer = primarySelection else { return }
        if engine.resetColorGrade(effect: effect, forLayer: layer) { refreshModel(force: true); loadParams(layerId: layer, effectId: effect) }
    }
    nonisolated static func lookImages(from dict: [String: Any]?) -> [UIImage]? {
        guard let dict, let data = dict["data"] as? Data,
              let w = (dict["width"] as? NSNumber)?.intValue, let h = (dict["height"] as? NSNumber)?.intValue,
              let n = (dict["count"] as? NSNumber)?.intValue, w > 0, h > 0, n > 0 else { return nil }
        let bytes = w * h * 4
        return (0..<n).compactMap { k in
            guard data.count >= (k + 1) * bytes else { return nil }
            return UIImage.fromRGBA(data.subdata(in: (k * bytes)..<((k + 1) * bytes)), width: w, height: h)
        }
    }
    nonisolated static func gradeScopes(from dict: [String: Any]?) -> GradeScopes? {
        guard let dict, let cols = (dict["columns"] as? NSNumber)?.intValue else { return nil }
        func shorts(_ key: String) -> [UInt16] {
            guard let d = dict[key] as? Data else { return [] }
            return d.withUnsafeBytes { Array($0.bindMemory(to: UInt16.self)) }
        }
        let hist = (dict["histogram"] as? [NSNumber])?.map(\.uint32Value) ?? []
        return GradeScopes(columns: cols, histogram: hist, waveform: shorts("waveform"), parade: shorts("parade"), vectorscope: shorts("vectorscope"))
    }
}

/// Um controle deslizante de parâmetro da Correção de cor (um passo de desfazer por arrasto).
private struct GradeSliderRow: View {
    @EnvironmentObject private var model: AureaModel
    let effect: UInt32
    let index: UInt32
    let label: String
    let range: ClosedRange<Float>
    var component: Int = 0
    @State private var editing = false
    var body: some View {
        let value = model.gradeParam(index)?.value[safe: component] ?? 0
        VStack(alignment: .leading, spacing: 2) {
            HStack {
                Text(label).font(.aurea(size: 13)).foregroundStyle(AureaColors.text).lineLimit(1)
                Spacer()
                Text(range.upperBound - range.lowerBound > 20 ? "\(Int(value.rounded()))" : String(format: "%.2f", value))
                    .font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
            }
            Slider(value: Binding(get: { Double(min(max(value, range.lowerBound), range.upperBound)) },
                                  set: { model.writeGrade(effect, index: index, component: component, value: Float($0)) }),
                   in: Double(range.lowerBound)...Double(range.upperBound),
                   onEditingChanged: { active in
                       if active && !editing { editing = true; model.beginGesture(label) }
                       if !active && editing { editing = false; model.endGesture() }
                   })
                .frame(minHeight: 44).accessibilityLabel(label).accessibilityIdentifier("grade.slider.\(index)")
        }.padding(.horizontal, 4)
        // A aba ou o painel saiu no meio do arrasto: fecha o passo de desfazer.
        .onDisappear { if editing { editing = false; model.endGesture() } }
    }
}

private extension Array {
    subscript(safe i: Int) -> Element? { indices.contains(i) ? self[i] : nil }
}

struct EditFiltersView: View {
    @EnvironmentObject private var model: AureaModel
    @State private var effect: UInt32?
    @State private var thumbs: [UIImage] = []
    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            if let effect {
                let look = Int((model.gradeParam(GradeParam.look)?.scalar ?? -1).rounded())
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 8) {
                        ForEach(-1..<gradeLookKeys.count, id: \.self) { value in
                            let label = AureaText.t(value < 0 ? "grade_none" : gradeLookKeys[value])
                            Button { model.applyColorLook(Int32(value), effect: effect) } label: {
                                VStack(spacing: 4) {
                                    ZStack {
                                        RoundedRectangle(cornerRadius: 10).fill(AureaColors.chip)
                                        if let image = thumbs[safe: value + 1] { Image(uiImage: image).resizable().scaledToFill() }
                                    }
                                    .frame(width: 70, height: 70).clipShape(RoundedRectangle(cornerRadius: 10))
                                    .overlay(RoundedRectangle(cornerRadius: 10).stroke(value == look ? AureaColors.accent : .clear, lineWidth: 2))
                                    Text(label).font(.aurea(size: 11)).lineLimit(1)
                                        .foregroundStyle(value == look ? AureaColors.accent : AureaColors.text)
                                }.frame(width: 74)
                            }.buttonStyle(.plain).accessibilityLabel(label).accessibilityIdentifier("grade.look.\(value)")
                        }
                    }.padding(.horizontal, 10)
                }
                if look >= 0 {
                    GradeSliderRow(effect: effect, index: GradeParam.mix, label: AureaText.t("grade_intensity"), range: 0...100)
                        .padding(.horizontal, 10)
                }
                if model.selectedLayer?.adjustment == true {
                    Text(AureaText.t("grade_global_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.horizontal, 14)
                }
            }
            Spacer(minLength: 0)
        }
        .padding(.top, 8)
        .onAppear { effect = model.colorGrade(role: 1); loadThumbs() }
        .onChange(of: model.primarySelection) { _ in effect = model.colorGrade(role: 1); loadThumbs() }
        // Só com o play PARADO (0.3.0): cada captura espera os quadros exatos
        // com a GPU presa e a prévia congelava/ficava preta tocando.
        .onChange(of: model.status.playhead / 15) { _ in if model.status.playing == 0 { loadThumbs() } }
        .onChange(of: model.status.playing) { playing in if playing == 0 { loadThumbs() } }
    }
    private func loadThumbs() {
        // O motor fora da thread principal (o modelo é @MainActor); as imagens
        // são montadas de volta nela.
        let engine = model.engine
        DispatchQueue.global(qos: .userInitiated).async {
            var dict: [String: Any]? = nil
            for attempt in 0..<6 {
                dict = engine.colorLookThumbnails(144)
                if dict != nil { break }
                Thread.sleep(forTimeInterval: 0.16 * Double(attempt + 1))
            }
            let result = dict
            DispatchQueue.main.async { if let images = AureaModel.lookImages(from: result) { thumbs = images } }
        }
    }
}

struct EditAdjustView: View {
    @EnvironmentObject private var model: AureaModel
    @State private var effect: UInt32?
    @State private var tab = 0
    @State private var tool = 0
    @State private var band = 0
    @State private var hueCurves = false
    @State private var scopes = false
    @State private var scopeKind = 0
    @State private var scopeData: GradeScopes?
    @State private var scopeJob: DispatchWorkItem?
    @State private var scopeBusy = false
    @State private var scopeDirty = false
    @State private var scopeVisible = false
    private var nodes: [EffectItem] { model.effects.filter { $0.typeId == fxEffectTypeId("aurea.color.grade") } }
    private let tools: [(UInt32, String, ClosedRange<Float>, Float)] = [
        (GradeParam.brightness, "grade_brightness", -100...100, 0), (GradeParam.contrast, "grade_contrast", -100...100, 0),
        (GradeParam.saturation, "grade_saturation", 0...200, 100), (GradeParam.exposure, "grade_exposure", -5...5, 0),
        (GradeParam.temperature, "grade_temperature", -100...100, 0), (GradeParam.tint, "grade_tint", -100...100, 0),
        (GradeParam.highlights, "grade_highlights", -100...100, 0), (GradeParam.shadows, "grade_shadows", -100...100, 0),
        (GradeParam.whites, "grade_whites", -100...100, 0), (GradeParam.blacks, "grade_blacks", -100...100, 0),
        (GradeParam.vibrance, "grade_vibrance", -100...100, 0), (GradeParam.sharpen, "grade_sharpen", 0...100, 0),
        (GradeParam.vignette, "grade_vignette", -100...100, 0), (GradeParam.grain, "grade_grain", 0...100, 0),
        (GradeParam.fade, "grade_fade", 0...100, 0),
    ]
    private let bands: [(String, Color)] = [
        ("grade_band_red", Color(red: 0.90, green: 0.22, blue: 0.21)), ("grade_band_orange", Color(red: 0.98, green: 0.55, blue: 0)),
        ("grade_band_yellow", Color(red: 0.99, green: 0.85, blue: 0.21)), ("grade_band_green", Color(red: 0.26, green: 0.63, blue: 0.28)),
        ("grade_band_aqua", Color(red: 0, green: 0.67, blue: 0.76)), ("grade_band_blue", Color(red: 0.12, green: 0.53, blue: 0.90)),
        ("grade_band_purple", Color(red: 0.56, green: 0.14, blue: 0.67)), ("grade_band_magenta", Color(red: 0.85, green: 0.11, blue: 0.38)),
    ]
    private let wheels: [(UInt32, UInt32?, String)] = [
        (GradeParam.lift, GradeParam.liftLuma, "grade_lift"), (GradeParam.gamma, GradeParam.gammaLuma, "grade_gamma"),
        (GradeParam.gain, GradeParam.gainLuma, "grade_gain"), (GradeParam.offset, GradeParam.offsetLuma, "grade_offset"),
        (GradeParam.shadowTint, nil, "grade_shadow_tint"), (GradeParam.highlightTint, nil, "grade_highlight_tint"),
    ]
    var body: some View {
        VStack(spacing: 6) {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 4) {
                    ForEach(Array(nodes.enumerated()), id: \.element.effectId) { index, node in
                        if index > 0 { Text("→").foregroundStyle(AureaColors.muted) }
                        Button { selectNode(node.effectId) } label: {
                            Text(AureaText.t("grade_node_number", index + 1)).font(.aurea(size: 12, weight: .medium))
                                .padding(.horizontal, 12).frame(height: 40)
                                .background(node.effectId == effect ? AureaColors.accent.opacity(0.2) : AureaColors.chip,
                                            in: RoundedRectangle(cornerRadius: 6))
                        }.buttonStyle(.plain).accessibilityIdentifier("grade.node.\(node.effectId)")
                            .accessibilityAddTraits(node.effectId == effect ? .isSelected : [])
                    }
                    Button(AureaText.t("grade_add_node")) {
                        if let node = model.colorGrade(role: 3) { selectNode(node) }
                    }
                        .frame(minHeight: 44).accessibilityIdentifier("grade.node.add")
                }
            }.accessibilityIdentifier("grade.nodes")
            HStack {
                Button(AureaText.t("grade_scopes")) { scopes.toggle(); loadScopes() }
                    .font(.aurea(size: 12)).padding(.horizontal, 10).frame(minHeight: 36)
                    .background(scopes ? AureaColors.accent.opacity(0.2) : AureaColors.chip).clipShape(Capsule())
                    .accessibilityIdentifier("grade.scopes")
                Spacer()
                if let effect, let node = nodes.first(where: { $0.effectId == effect }), let layer = model.primarySelection {
                    Toggle(AureaText.t("grade_node_enabled"), isOn: Binding(get: { node.enabled }, set: { enabled in
                        model.mutate { $0.setEffect(effect, forLayer: layer, enabled: enabled) }
                        model.refreshSelectedLayer()
                    })).labelsHidden().accessibilityLabel(AureaText.t("grade_node_enabled"))
                        .accessibilityIdentifier("grade.node.enabled")
                    Menu {
                        Button(AureaText.t("grade_node_previous")) { moveNode(effect, direction: -1) }
                        Button(AureaText.t("grade_node_next")) { moveNode(effect, direction: 1) }
                        Button(AureaText.t("common_delete")) { model.removeEffectWithUndo(effect) }
                    } label: { Text("⋯").frame(width: 44, height: 44) }
                        .accessibilityLabel(AureaText.t("grade_node_actions")).accessibilityIdentifier("grade.node.menu")
                }
                if let effect {
                    Button(AureaText.t("grade_reset")) { model.resetColorGrade(effect: effect) }
                        .font(.aurea(size: 13)).frame(minHeight: 44).accessibilityIdentifier("grade.reset")
                }
            }.padding(.horizontal, 10)
            if scopes { scopesView }
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    ForEach(Array(["grade_tab_basic", "grade_tab_hsl", "grade_tab_curves", "grade_tab_wheels", "grade_tab_more", "grade_window"].enumerated()), id: \.offset) { index, label in
                        Button { tab = index } label: {
                            Text(AureaText.t(label)).font(.aurea(size: 12, weight: .medium))
                                .padding(.horizontal, 12).frame(minHeight: 40)
                                .background(tab == index ? AureaColors.accent.opacity(0.18) : AureaColors.chip,
                                            in: RoundedRectangle(cornerRadius: 6))
                        }.buttonStyle(.plain).accessibilityAddTraits(tab == index ? .isSelected : [])
                    }
                }.padding(.horizontal, 10)
            }
            if let effect, let layer = model.primarySelection {
                ScrollView {
                    switch tab {
                    case 0: basicTab(effect)
                    case 1: hslTab(effect)
                    case 2: curvesTab(effect, layer: layer)
                    case 3: wheelsTab(effect)
                    case 5: windowTab(effect)
                    default: moreTab(effect, layer: layer)
                    }
                }
            }
            Spacer(minLength: 0)
        }
        .padding(.top, 6)
        .onAppear { scopeVisible = true; effect = model.colorGrade(role: 2) ?? nodes.last?.effectId }
        .onChange(of: model.primarySelection) { _ in effect = model.colorGrade(role: 2) ?? nodes.last?.effectId }
        .onChange(of: model.effects) { _ in synchronizeNode() }
        .onChange(of: model.status.modelRevision) { _ in if scopes && model.status.playing == 0 { loadScopes() } }
        .onChange(of: model.status.playhead) { _ in if model.status.playing == 0 { loadScopes() } }
        .onChange(of: model.status.playing) { _ in if model.status.playing == 0 { loadScopes() } }
        .onDisappear { scopeVisible = false; scopeJob?.cancel(); scopeJob = nil }

    }

    private func selectNode(_ id: UInt32) {
        effect = id
        if let layer = model.primarySelection { model.loadParams(layerId: layer, effectId: id) }
    }

    private func synchronizeNode() {
        if let effect, nodes.contains(where: { $0.effectId == effect }) { return }
        if let node = nodes.last { selectNode(node.effectId) }
        else { effect = model.colorGrade(role: 2) }
    }

    private func moveNode(_ id: UInt32, direction: Int) {
        guard let layer = model.primarySelection, let index = nodes.firstIndex(where: { $0.effectId == id }),
              nodes.indices.contains(index + direction) else { return }
        let target = nodes[index + direction].effectId
        let all = model.engine.effects(forLayer: layer).compactMap { ($0["effectId"] as? NSNumber)?.uint32Value }
        guard let destination = all.firstIndex(of: target) else { return }
        model.mutate { $0.moveEffect(id, inLayer: layer, to: UInt32(destination)) }
        model.refreshSelectedLayer()
    }

    private func windowTab(_ effect: UInt32) -> some View {
        let shape = Int(model.gradeParam(79)?.value.first ?? 0)
        return VStack(spacing: 8) {
            Picker(AureaText.t("grade_window"), selection: Binding(get: { shape }, set: {
                model.writeGrade(effect, index: 79, value: Float($0))
            })) {
                Text(AureaText.t("grade_none")).tag(0)
                Text(AureaText.t("grade_window_rectangle")).tag(1)
                Text(AureaText.t("grade_window_ellipse")).tag(2)
            }.pickerStyle(.segmented).accessibilityIdentifier("grade.window")
            if shape > 0 {
                GradeSliderRow(effect: effect, index: 80, label: "X", range: 0...1, component: 0)
                GradeSliderRow(effect: effect, index: 80, label: "Y", range: 0...1, component: 1)
                GradeSliderRow(effect: effect, index: 81, label: AureaText.t("grade_window_width"), range: 0.01...2, component: 0)
                GradeSliderRow(effect: effect, index: 81, label: AureaText.t("grade_window_height"), range: 0.01...2, component: 1)
                GradeSliderRow(effect: effect, index: 82, label: AureaText.t("grade_window_rotation"), range: -180...180)
                GradeSliderRow(effect: effect, index: 83, label: AureaText.t("grade_q_softness"), range: 0...100)
                ForEach([84, 85], id: \.self) { index in
                    Toggle(AureaText.t(index == 84 ? "grade_q_invert" : "grade_q_show"), isOn: Binding(
                        get: { (model.gradeParam(UInt32(index))?.value.first ?? 0) > 0.5 },
                        set: { model.writeGrade(effect, index: UInt32(index), value: $0 ? 1 : 0) }))
                }
            }
        }.padding(.horizontal, 10)
    }
    @ViewBuilder private func basicTab(_ effect: UInt32) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    ForEach(tools.indices, id: \.self) { i in
                        let t = tools[i]
                        let v = model.gradeParam(t.0)?.scalar ?? t.3
                        let changed = abs(v - t.3) > 0.001
                        Button { tool = i } label: {
                            VStack(spacing: 4) {
                                Text(changed ? "\(Int(v.rounded()))" : "•").font(.aurea(size: 11))
                                    .frame(width: 40, height: 40).background(i == tool ? AureaColors.accent.opacity(0.2) : AureaColors.chip)
                                    .clipShape(Circle()).foregroundStyle(changed ? AureaColors.accent : AureaColors.muted)
                                Text(AureaText.t(t.1)).font(.aurea(size: 11)).lineLimit(1)
                                    .foregroundStyle(i == tool ? AureaColors.accent : AureaColors.text)
                            }.frame(width: 68)
                        }.buttonStyle(.plain).accessibilityLabel(AureaText.t(t.1)).accessibilityIdentifier("grade.tool.\(t.0)")
                    }
                }.padding(.horizontal, 10)
            }
            let t = tools[min(max(tool, 0), tools.count - 1)]
            GradeSliderRow(effect: effect, index: t.0, label: AureaText.t(t.1), range: t.2).padding(.horizontal, 10)
        }
    }
    @ViewBuilder private func hslTab(_ effect: UInt32) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                ForEach(bands.indices, id: \.self) { i in
                    Circle().fill(bands[i].1).frame(width: 32, height: 32)
                        .overlay(Circle().stroke(AureaColors.text, lineWidth: i == band ? 3 : 0))
                        .onTapGesture { band = i }.accessibilityLabel(AureaText.t(bands[i].0)).accessibilityIdentifier("grade.band.\(i)")
                    if i < bands.count - 1 { Spacer(minLength: 0) }
                }
            }.padding(.horizontal, 12)
            Text(AureaText.t(bands[band].0)).font(.aurea(size: 14)).foregroundStyle(AureaColors.text).padding(.horizontal, 14)
            let base = GradeParam.hsl + UInt32(band * 3)
            GradeSliderRow(effect: effect, index: base, label: AureaText.t("grade_hue"), range: -100...100)
            GradeSliderRow(effect: effect, index: base + 1, label: AureaText.t("grade_saturation"), range: -100...100)
            GradeSliderRow(effect: effect, index: base + 2, label: AureaText.t("grade_luminance"), range: -100...100)
        }.padding(.horizontal, 10)
    }
    @ViewBuilder private func curvesTab(_ effect: UInt32, layer: Int64) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            Picker("", selection: $hueCurves) { Text("RGB").tag(false); Text(AureaText.t("grade_hue")).tag(true) }
                .pickerStyle(.segmented).accessibilityIdentifier("grade.curves.mode")
            if hueCurves {
                ColorCurveEditor(layer: layer, effect: effect, param: GradeParam.hueCurves,
                                 channelNames: [AureaText.t("grade_hue_vs_hue"), AureaText.t("grade_hue_vs_sat"),
                                                AureaText.t("grade_hue_vs_luma"), AureaText.t("grade_luma_vs_sat")])
                    .id("hue-\(effect)")
            } else {
                ColorCurveEditor(layer: layer, effect: effect, param: GradeParam.curves).id("rgb-\(effect)")
            }
        }.padding(.horizontal, 10)
    }
    @ViewBuilder private func wheelsTab(_ effect: UInt32) -> some View {
        LazyVGrid(columns: [GridItem(.adaptive(minimum: 140), spacing: 8)], spacing: 14) {
            ForEach(wheels.indices, id: \.self) { index in
                let wheel = wheels[index]
                let value = model.gradeParam(wheel.0)?.value ?? [0, 0]
                VStack(spacing: 6) {
                    Text(AureaText.t(wheel.2)).font(.aurea(size: 12)).foregroundStyle(AureaColors.text)
                    GradeWheelView(x: value[safe: 0] ?? 0, y: value[safe: 1] ?? 0, label: AureaText.t(wheel.2),
                                   onBegin: { model.beginGesture(AureaText.t(wheel.2)) },
                                   onChange: { x, y in model.writeGradePoint(effect, index: wheel.0, x: x, y: y) },
                                   onEnd: { model.endGesture() })
                        .frame(width: 140, height: 140).accessibilityIdentifier("grade.wheel.\(wheel.0)")
                    if let luma = wheel.1 {
                        GradeSliderRow(effect: effect, index: luma, label: AureaText.t("grade_luminance"), range: -100...100)
                    }
                    if wheel.0 == GradeParam.shadowTint || wheel.0 == GradeParam.highlightTint {
                        GradeSliderRow(effect: effect, index: GradeParam.tintBalance, label: AureaText.t("grade_tint_balance"), range: -100...100)
                    }
                }
            }
        }.padding(8)
    }
    @ViewBuilder private func moreTab(_ effect: UInt32, layer: Int64) -> some View {
        let profiles = [AureaText.t("grade_log_none"), "S-Log3 (Sony)", "LogC3 (ARRI)", "V-Log (Panasonic)", "Apple Log", "Cineon"]
        let profile = Int((model.gradeParam(GradeParam.log)?.scalar ?? 0).rounded())
        let qualifier = (model.gradeParam(GradeParam.qualifier)?.scalar ?? 0) >= 0.5
        VStack(alignment: .leading, spacing: 8) {
            Text(AureaText.t("grade_log_profile")).font(.aurea(size: 13)).foregroundStyle(AureaColors.text)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    ForEach(profiles.indices, id: \.self) { i in
                        Button(profiles[i]) { model.writeGrade(effect, index: GradeParam.log, value: Float(i)) }
                            .font(.aurea(size: 12)).padding(.horizontal, 10).frame(minHeight: 36)
                            .background(i == profile ? AureaColors.accent.opacity(0.2) : AureaColors.chip).clipShape(Capsule())
                            .accessibilityIdentifier("grade.log.\(i)")
                    }
                }
            }
            Text(AureaText.t("grade_lut")).font(.aurea(size: 13)).foregroundStyle(AureaColors.text)
            CubeLutImportRow(layer: layer, effect: effect)
            GradeSliderRow(effect: effect, index: GradeParam.lutIntensity, label: AureaText.t("grade_lut_intensity"), range: 0...100)
            Toggle(AureaText.t("grade_secondary"), isOn: Binding(get: { qualifier },
                set: { model.writeGrade(effect, index: GradeParam.qualifier, value: $0 ? 1 : 0) }))
                .font(.aurea(size: 13)).accessibilityIdentifier("grade.secondary")
            if qualifier {
                GradeSliderRow(effect: effect, index: GradeParam.qHue, label: AureaText.t("grade_q_hue"), range: 0...360)
                GradeSliderRow(effect: effect, index: GradeParam.qWidth, label: AureaText.t("grade_q_width"), range: 1...180)
                GradeSliderRow(effect: effect, index: GradeParam.qSoft, label: AureaText.t("grade_q_softness"), range: 0...100)
                ForEach([(GradeParam.qShow, "grade_q_show"), (GradeParam.qInvert, "grade_q_invert")], id: \.0) { item in
                    Toggle(AureaText.t(item.1), isOn: Binding(get: { (model.gradeParam(item.0)?.scalar ?? 0) >= 0.5 },
                        set: { model.writeGrade(effect, index: item.0, value: $0 ? 1 : 0) }))
                        .font(.aurea(size: 13)).accessibilityIdentifier("grade.switch.\(item.0)")
                }
                GradeSliderRow(effect: effect, index: GradeParam.qHueShift, label: AureaText.t("grade_q_hue_shift"), range: -180...180)
                GradeSliderRow(effect: effect, index: GradeParam.qSat, label: AureaText.t("grade_saturation"), range: -100...100)
                GradeSliderRow(effect: effect, index: GradeParam.qExposure, label: AureaText.t("grade_exposure"), range: -3...3)
            }
            GradeSliderRow(effect: effect, index: GradeParam.pivot, label: AureaText.t("grade_pivot"), range: 0...100)
        }.padding(.horizontal, 10)
    }
    private func loadScopes() {
        guard scopes, scopeVisible, model.status.playing == 0 else { return }
        scopeDirty = true
        scopeJob?.cancel()
        let job = DispatchWorkItem {
            guard scopes, scopeVisible, model.status.playing == 0, !scopeBusy else { return }
            scopeJob = nil
            scopeBusy = true
            scopeDirty = false
            let engine = model.engine, project = model.projectURL, layer = model.primarySelection
            DispatchQueue.global(qos: .userInitiated).async {
                let dict = engine.colorScopes(192)
                DispatchQueue.main.async {
                    scopeBusy = false
                    if scopeVisible && scopes && model.projectURL == project && model.primarySelection == layer {
                        scopeData = AureaModel.gradeScopes(from: dict)
                    }
                    if scopeDirty { loadScopes() }
                }
            }
        }
        scopeJob = job
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.12, execute: job)
    }
    @ViewBuilder private var scopesView: some View {
        VStack(spacing: 4) {
            Picker("", selection: $scopeKind) {
                Text(AureaText.t("grade_scope_histogram")).tag(0); Text(AureaText.t("grade_scope_waveform")).tag(1)
                Text(AureaText.t("grade_scope_parade")).tag(2); Text(AureaText.t("grade_scope_vectorscope")).tag(3)
            }.pickerStyle(.segmented)
            Canvas { context, size in
                guard let s = scopeData else { return }
                switch scopeKind {
                case 0:
                    let peak = CGFloat(max(1, s.histogram.max() ?? 1))
                    let colors: [Color] = [.red, .green, .blue, .white]
                    for c in 0..<4 where s.histogram.count >= (c + 1) * 256 {
                        var path = Path()
                        for i in 0..<256 {
                            let p = CGPoint(x: CGFloat(i) / 255 * size.width, y: size.height - CGFloat(s.histogram[c * 256 + i]) / peak * size.height)
                            if i == 0 { path.move(to: p) } else { path.addLine(to: p) }
                        }
                        context.stroke(path, with: .color(colors[c].opacity(c == 3 ? 0.55 : 0.8)), lineWidth: 1.2)
                    }
                case 1, 2:
                    let parade = scopeKind == 2
                    let groups = parade ? 3 : 1
                    let cols = max(1, s.columns)
                    let source = parade ? s.parade : s.waveform
                    let peak = Double(max(1, source.max() ?? 1))
                    let cw = size.width / CGFloat(cols * groups), ch = size.height / 128
                    let tint: [Color] = [.red, .green, .blue]
                    for g in 0..<groups { for x in 0..<cols { for yb in 0..<128 {
                        let idx = parade ? (g * cols + x) * 128 + yb : x * 128 + yb
                        guard idx < source.count, source[idx] > 0 else { continue }
                        let a = min(1, 0.15 + 0.85 * (Double(source[idx]) / peak).squareRoot())
                        context.fill(Path(CGRect(x: CGFloat(g * cols + x) * cw, y: size.height - CGFloat(yb + 1) * ch, width: cw + 0.5, height: ch + 0.5)),
                                     with: .color((parade ? tint[g] : Color(red: 0.62, green: 1, blue: 0.66)).opacity(a)))
                    } } }
                default:
                    let side = min(size.width, size.height), ox = (size.width - side) / 2, cell = side / 128
                    let peak = Double(max(1, s.vectorscope.max() ?? 1))
                    context.stroke(Path(ellipseIn: CGRect(x: ox, y: 0, width: side, height: side)), with: .color(.white.opacity(0.2)))
                    for vy in 0..<128 { for vx in 0..<128 {
                        let v = s.vectorscope[safe: vy * 128 + vx] ?? 0
                        guard v > 0 else { continue }
                        let a = min(1, 0.2 + 0.8 * (Double(v) / peak).squareRoot())
                        context.fill(Path(CGRect(x: ox + CGFloat(vx) * cell, y: CGFloat(vy) * cell, width: cell + 0.5, height: cell + 0.5)),
                                     with: .color(Color(red: 0.62, green: 1, blue: 0.66).opacity(a)))
                    } }
                }
            }
            .frame(height: 118).background(Color(white: 0.06)).accessibilityIdentifier("grade.scope.view")
        }.padding(.horizontal, 10)
    }
}

/// Roda de cor: o ponto no disco é (cos, sen) da matiz × força, como o `wheel()`
/// do color_grade.frag (matiz 0 = vermelho, sentido anti-horário com y para cima).
private struct GradeWheelView: View {
    let x: Float
    let y: Float
    let label: String
    let onBegin: () -> Void
    let onChange: (Float, Float) -> Void
    let onEnd: () -> Void
    @State private var dragging = false
    var body: some View {
        GeometryReader { geo in
            let r = min(geo.size.width, geo.size.height) / 2
            let center = CGPoint(x: geo.size.width / 2, y: geo.size.height / 2)
            ZStack {
                // Cores no sentido horário a partir das 3 h: matiz = 1 − t.
                Circle().fill(AngularGradient(gradient: Gradient(colors: (0...12).map { Color(hue: Double((12 - $0) % 12) / 12, saturation: 1, brightness: 1) }),
                                              center: .center, startAngle: .degrees(0), endAngle: .degrees(360)))
                Circle().fill(RadialGradient(colors: [Color(white: 0.55), Color(white: 0.55).opacity(0)], center: .center, startRadius: 0, endRadius: r))
                Circle().stroke(Color.white.opacity(0.35), lineWidth: 1)
                Circle().stroke(Color.white, lineWidth: 2.5).frame(width: 18, height: 18)
                    .background(Circle().fill(Color.black.opacity(0.45)).frame(width: 22, height: 22))
                    .position(x: center.x + CGFloat(min(max(x, -1), 1)) * r, y: center.y - CGFloat(min(max(y, -1), 1)) * r)
            }
            .contentShape(Circle())
            .gesture(DragGesture(minimumDistance: 0).onChanged { value in
                if !dragging { dragging = true; onBegin() }
                var px = Float((value.location.x - center.x) / r), py = Float(-(value.location.y - center.y) / r)
                let d = (px * px + py * py).squareRoot()
                if d > 1 { px /= d; py /= d }
                onChange(px, py)
            }.onEnded { _ in if dragging { dragging = false; onEnd() } })
            .simultaneousGesture(TapGesture(count: 2).onEnded { onBegin(); onChange(0, 0); onEnd() })
        }
        .accessibilityLabel(label)
        .onDisappear { if dragging { dragging = false; onEnd() } }
    }
}
