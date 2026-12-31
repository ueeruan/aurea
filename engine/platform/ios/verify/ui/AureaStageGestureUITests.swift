// Native UI-test target source. Simulator execution is required to validate it.
// These tests operate the launched application; they never link/call its engine.
import XCTest
import UIKit

@MainActor final class AureaStageGestureUITests: XCTestCase {
    private var app: XCUIApplication!
    private var runID = ""
    private var stage: XCUIElement { app.otherElements["aurea.parity.stage"].firstMatch }

    override func setUpWithError() throws {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
    }

    override func tearDownWithError() throws {
        if let app, app.state == .runningForeground {
            let screenshot = XCTAttachment(screenshot: app.screenshot())
            screenshot.name = "Final application screen"
            screenshot.lifetime = .keepAlways
            add(screenshot)
            attach("Final accessibility tree", app.debugDescription)
            if let value = stage.value as? String { attach("Final core probe", value) }
            app.terminate()
        }
        app = nil
    }

    // Omega chrome (área 02, P0-5): a barra de reprodução da referência tem 7
    // células — ↶ ↷ ⇤ ▶ ⇥ · Copiar e colar · painel; grade, prévia rápida e
    // camadas saíram da barra. 0.3.3 recursos: o marcador da 0.3.2 voltou (8 células).
    func testTransportHasTheSevenReferenceCells() throws {
        _ = try launch("timeline-markers")
        let ids = ["transport.undo", "transport.redo", "transport.previous", "transport.play",
                   "transport.next", "transport.marker", "transport.copyPaste", "transport.viewModes"]
        var frames: [CGRect] = []
        for id in ids {
            let button = app.buttons[id].firstMatch
            XCTAssertTrue(button.waitForExistence(timeout: 5), id)
            frames.append(button.frame)
        }
        for index in 1..<frames.count {
            XCTAssertLessThanOrEqual(frames[index - 1].maxX, frames[index].minX + 1, ids[index])
        }
        for gone in ["transport.grid", "transport.fastPreview", "transport.layers"] {
            XCTAssertFalse(app.buttons[gone].firstMatch.exists, gone)
        }
        // O último botão abre a coluna de modos à direita da prévia.
        app.buttons["transport.viewModes"].firstMatch.tap()
        XCTAssertTrue(app.otherElements["viewmode.column"].firstMatch.waitForExistence(timeout: 5))
        app.buttons["transport.viewModes"].firstMatch.tap()
    }

    // 0.3.4 (relato do iPhone 13): na folha "Novo projeto" a caixa de fps ficava
    // cinza no toque e não abria nada; na 0.3.4 os testadores ainda viam isso
    // (bug 6b). Bug 6b (0.3.5): a caixa abre o menu NATIVO. Toca a caixa com um
    // toque de dedo, a opção aparece por cima da folha, escolhe outra taxa, o
    // valor muda; abre de novo e troca outra vez (a caixa não morre); o mesmo
    // com a resolução; e o projeto criado sai com a taxa e a resolução escolhidas.
    func testNewProjectFpsDropdownOpensOverTheSheetAndChangesTheValue() throws {
        try launchHome()
        let create = app.buttons["home.create"].firstMatch
        XCTAssertTrue(create.waitForExistence(timeout: 20))
        create.tap()
        XCTAssertTrue(element("newProject.sheet").waitForExistence(timeout: 5))
        let fps = element("newProject.fps")
        try bringIntoView(fps, scrolling: element("newProject.sheet"))
        let before = fps.value as? String ?? ""
        let target = before.hasPrefix("24 ") ? 60 : 24
        let other = target == 24 ? 60 : 24

        try choose(fps, option: "newProject.fps.\(target)", label: "\(target) fps")
        XCTAssertTrue(waitForValue(fps, prefix: "\(target) "), "The fps box kept \(fps.value as? String ?? "nil")")

        // Abre de novo e troca outra vez: a caixa continua viva depois do primeiro uso.
        try choose(fps, option: "newProject.fps.\(other)", label: "\(other) fps")
        XCTAssertTrue(waitForValue(fps, prefix: "\(other) "), "The fps box died after the first use")

        // A resolução usa a mesma caixa (16:9 escolhido: a folha pode lembrar a Livre).
        let wide = element("newProject.aspect.16x9")
        XCTAssertTrue(wide.waitForExistence(timeout: 5)); wide.tap()
        let resolution = element("newProject.resolution")
        XCTAssertTrue(resolution.waitForExistence(timeout: 5), "16:9 shows the resolution box, not the free size")
        try bringIntoView(resolution, scrolling: element("newProject.sheet"))
        let target720 = (resolution.value as? String ?? "").hasPrefix("720p") ? 1080 : 720
        try choose(resolution, option: "newProject.resolution.\(target720)", label: "\(target720)p")
        XCTAssertTrue(waitForValue(resolution, prefix: "\(target720)p"), "The resolution box kept \(resolution.value as? String ?? "nil")")
        let frameText = target720 == 720 ? "1280 × 720" : "1920 × 1080"
        XCTAssertTrue(app.staticTexts[frameText].firstMatch.waitForExistence(timeout: 3), "The frame size under Resolution did not follow")
    }

    // 0.3.4: o mesmo defeito nos Ajustes do projeto (painel do editor). Bug 6b
    // (0.3.5): fps e resolução mudam a composição de verdade (sonda do motor).
    func testProjectSettingsFpsDropdownOpensAndChangesTheCompositionRate() throws {
        let initial = try launch("transform")
        let gear = app.buttons["editor.projectMenu"].firstMatch
        XCTAssertTrue(gear.waitForExistence(timeout: 5))
        gear.tap()
        XCTAssertTrue(element("projectSettings").waitForExistence(timeout: 5))
        let fps = element("projectSettings.fps")
        try bringIntoView(fps, scrolling: element("projectSettings"))
        let before = fps.value as? String ?? ""
        let target = before.hasPrefix("60 ") ? 24 : 60
        let other = target == 60 ? 24 : 60

        try choose(fps, option: "projectSettings.fps.\(target)", label: "\(target) fps")
        XCTAssertTrue(waitForValue(fps, prefix: "\(target) "), "The project fps stayed \(fps.value as? String ?? "nil")")

        // E abre de novo depois do primeiro uso.
        try choose(fps, option: "projectSettings.fps.\(other)", label: "\(other) fps")
        XCTAssertTrue(waitForValue(fps, prefix: "\(other) "), "The fps box died after the first use")

        // A resolução (lado menor) muda o tamanho da composição no motor.
        let resolution = element("projectSettings.resolution")
        try bringIntoView(resolution, scrolling: element("projectSettings"))
        let short = min(initial.compositionWidth, initial.compositionHeight)
        let side = abs(short - 720) < 1 ? 1080 : 720
        try choose(resolution, option: "projectSettings.resolution.\(side)", label: "\(side)p")
        _ = try awaitSnapshot("Project settings resolution reaches the core") {
            abs(min($0.compositionWidth, $0.compositionHeight) - Double(side)) < 1
        }
    }

    // Bug 6b (0.3.5): "rotação e X/Y/Z não respondem ao toque". Toques de DEDO
    // (o dedo fica 150–180 ms na tela): o campo X abre o teclado e grava; a roda
    // de rotação abre o teclado com um toque parado (antes só valia até 100 ms)
    // e grava o ângulo. Par do `FieldsRespondToTouchTest` do Android.
    func testTransformXFieldAndRotationDialRespondToAFingerTap() throws {
        _ = try launch("transform")
        let x = element("transform.position.x")
        XCTAssertTrue(x.waitForExistence(timeout: 5)); XCTAssertTrue(x.isHittable)
        x.press(forDuration: 0.15)
        let confirm = element("numeric.keypad.confirm")
        XCTAssertTrue(confirm.waitForExistence(timeout: 5), "A finger tap on X did not open the keypad")
        key("5").tap(); key("0").tap()
        confirm.tap()
        _ = try awaitSnapshot("X typed on the keypad reaches the core") { abs($0.detail.position[0] - 50) < 0.01 }
        XCTAssertTrue(waitGone(confirm))

        // Segurar o campo também digita (o soltar não abre outro teclado por cima).
        x.press(forDuration: 0.8)
        XCTAssertTrue(confirm.waitForExistence(timeout: 5), "Holding X did not open the keypad")
        element("numeric.keypad.cancel").tap()
        XCTAssertTrue(waitGone(confirm))

        // Girar (2ª aba) e a roda: toque parado de 180 ms.
        let rotate = element("panel.tab.1")   // Girar (o `transform.tab.rotate` é só um id por cima, sem toque)
        XCTAssertTrue(rotate.waitForExistence(timeout: 5)); rotate.tap()
        let dial = element("transform.rotation.dial")
        XCTAssertTrue(dial.waitForExistence(timeout: 5)); XCTAssertTrue(dial.isHittable)
        dial.press(forDuration: 0.18)
        XCTAssertTrue(confirm.waitForExistence(timeout: 5), "A finger tap on the rotation dial did not open the keypad")
        key("4").tap(); key("5").tap()
        confirm.tap()
        _ = try awaitSnapshot("The dial keypad angle reaches the core") { abs($0.detail.rotation[2] - 45) < 0.01 }
    }

    /// Uma tecla do teclado numérico (dentro da rolagem dele, não um "5" qualquer da tela).
    private func key(_ label: String) -> XCUIElement {
        element("numeric.keypad.scroll").buttons[label].firstMatch
    }

    /// Bug 6b (0.3.5): abre a caixa suspensa (menu nativo) com um toque de dedo e
    /// toca na opção — pelo id, ou pelo texto da linha quando o sistema não leva o
    /// id para o item do menu.
    private func choose(_ box: XCUIElement, option id: String, label: String) throws {
        box.press(forDuration: 0.12)
        var option = element(id)
        if !option.waitForExistence(timeout: 2) {
            option = app.descendants(matching: .any)
                .matching(NSPredicate(format: "label BEGINSWITH %@ AND NOT (identifier BEGINSWITH %@)", label, box.identifier))
                .firstMatch
        }
        guard option.waitForExistence(timeout: 5) else {
            XCTFail("The menu of \(box.identifier) did not show \(label)")
            throw ProbeError.missing
        }
        XCTAssertTrue(option.isHittable, "\(label) is behind the sheet")
        option.tap()
        XCTAssertTrue(waitGone(option), "The menu of \(box.identifier) did not close after picking \(label)")
    }

    /// A Home do app de verdade (cena DEBUG "home": inglês, sem notas de versão nem boas-vindas).
    private func launchHome() throws {
        runID = UUID().uuidString
        app = XCUIApplication(bundleIdentifier: "com.aurea.aurea")
        app.launchEnvironment["AUREA_PARITY_SCENE"] = "home"
        app.launchEnvironment["AUREA_UI_TEST_PROBE"] = "1"
        app.launchEnvironment["AUREA_UI_TEST_RUN_ID"] = runID
        app.launch()
    }

    private func element(_ id: String) -> XCUIElement {
        app.descendants(matching: .any).matching(identifier: id).firstMatch
    }

    private func bringIntoView(_ target: XCUIElement, scrolling container: XCUIElement) throws {
        XCTAssertTrue(target.waitForExistence(timeout: 5))
        for _ in 0..<4 where !target.isHittable && container.exists { container.swipeUp() }
        guard target.isHittable else {
            XCTFail("\(target) is not reachable")
            throw ProbeError.missing
        }
    }

    private func waitGone(_ target: XCUIElement, timeout: TimeInterval = 5) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while target.exists && Date() < deadline { RunLoop.current.run(until: Date().addingTimeInterval(0.05)) }
        return !target.exists
    }

    private func waitForValue(_ target: XCUIElement, prefix: String, timeout: TimeInterval = 5) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        repeat {
            if (target.value as? String)?.hasPrefix(prefix) == true { return true }
            RunLoop.current.run(until: Date().addingTimeInterval(0.05))
        } while Date() < deadline
        return false
    }

    func testTimelineMarkersRemainOverClipsWhenFilteringZoomingAndScrubbing() throws {
        let before = try launch("timeline-markers")
        XCTAssertEqual(before.markerCount, 3)
        _ = try awaitSnapshot("Marker viewport is centered on frame60") { $0.corePlayhead == 60 }
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        func assertGuides(_ label: String) throws {
            let shot = timeline.screenshot()
            let image = try XCTUnwrap(shot.image.cgImage)
            let width = image.width, height = image.height
            let scale = CGFloat(width) / timeline.frame.width
            let minimumRun = max(14 * scale, (CGFloat(height) - 44 * scale) * 0.65)
            var rgba = [UInt8](repeating: 0, count: width * height * 4)
            let rendered = rgba.withUnsafeMutableBytes { bytes -> Bool in
                guard let context = CGContext(data: bytes.baseAddress, width: width, height: height,
                    bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue | CGBitmapInfo.byteOrder32Big.rawValue) else { return false }
                context.draw(image, in: CGRect(x: 0, y: 0, width: CGFloat(width), height: CGFloat(height)))
                return true
            }
            XCTAssertTrue(rendered)
            var groups = 0, previous = -10
            for x in 0..<width {
                var run = 0, longest = 0
                for y in 0..<height {
                    let p = (y * width + x) * 4
                    if rgba[p] > 140 && rgba[p + 2] > 140 && rgba[p + 1] < 64 {
                        run += 1; longest = max(longest, run)
                    } else { run = 0 }
                }
                if CGFloat(longest) >= minimumRun {
                    if x > previous + 1 { groups += 1 }
                    previous = x
                }
            }
            XCTAssertGreaterThanOrEqual(groups, 2, "\(label): two off-playhead guides must cross the clip area")
            XCTAssertEqual(try snapshot().markerCount, 3, "Viewport changes must preserve marker data")
            let attachment = XCTAttachment(screenshot: shot)
            attachment.name = label; attachment.lifetime = .keepAlways; add(attachment)
        }
        try assertGuides("Markers in compact selection")
        let filter = app.buttons["timeline.showAllLayers"].firstMatch
        XCTAssertTrue(filter.waitForExistence(timeout: 5)); filter.tap()
        try assertGuides("Markers with all timeline rows")
        timeline.pinch(withScale: 1.5, velocity: 1)
        try assertGuides("Markers after timeline zoom")
        let rect = timeline.frame
        let start = CGPoint(x: rect.midX + 20, y: rect.minY + 8)
        let end = CGPoint(x: start.x + 20, y: start.y)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end), withVelocity: .slow, thenHoldForDuration: 0.1)
        _ = try awaitSnapshot("Scrubbing changes the visible timeline interval") { $0.corePlayhead != 60 }
        try assertGuides("Markers after timeline scrub")
    }

    func testMotionBlurCenterUsesDegreesAndOneUndoPreservesQuality() throws {
        let before = try launch("motion-blur-controls")
        let initial = try XCTUnwrap(before.motionBlurSettings)
        XCTAssertEqual(initial.count, 6)
        XCTAssertEqual(initial[1], 181, accuracy: 0.001)
        XCTAssertEqual(initial[2], 45, accuracy: 0.001)
        // F10: the scene opens Project settings on "Preview & render", where the
        // composition shutter lives as one flat list (no Advanced group).
        XCTAssertTrue(element("projectSettings").waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["projectSettings.tab.render"].firstMatch.isSelected)
        let shutter = app.descendants(matching: .any)["motionblur.shutter"].firstMatch
        XCTAssertTrue(shutter.waitForExistence(timeout: 5))
        XCTAssertTrue((shutter.value as? String ?? "").contains("°"))
        XCTAssertFalse(app.buttons["motionblur.advanced"].exists)
        let center = app.buttons["motionblur.center"].firstMatch
        XCTAssertTrue(center.waitForExistence(timeout: 5))
        for identifier in ["phase", "samples", "adaptive", "center"] {
            XCTAssertEqual(app.descendants(matching: .any)
                .matching(identifier: "motionblur.\(identifier)").count, 1, identifier)
        }
        if !center.isHittable { try bringIntoView(center, scrolling: element("projectSettings")) }
        center.tap()
        let changed = try awaitSnapshot("Center places the shutter around the frame") {
            ($0.motionBlurSettings?.count ?? 0) == 6 && abs($0.motionBlurSettings![2] + 90.5) < 0.001
        }
        XCTAssertEqual(changed.motionBlurSettings?[1], initial[1])
        XCTAssertEqual(Array(try XCTUnwrap(changed.motionBlurSettings).suffix(3)), Array(initial.suffix(3)))
        try undo()
        let restored = try awaitSnapshot("One undo restores the whole composition blur edit") {
            $0.motionBlurSettings == initial
        }
        XCTAssertEqual(restored.motionBlurSettings, initial)
    }

    func testMotionBlurTextExportCompletesAt1080p() throws {
        try assertTextExport("motion-blur-export")
    }
    private func dismissTypingIntroductionIfNeeded() {
        // A freshly provisioned simulator can show the system swipe-typing
        // tutorial on its first keyboard. It is not part of the editor.
        let introduction = app.otherElements["UIContinuousPathIntroductionView"].firstMatch
        guard introduction.waitForExistence(timeout: 1) else { return }
        let next = introduction.buttons["Continue"].firstMatch
        XCTAssertTrue(next.waitForExistence(timeout: 3) && next.isHittable)
        next.tap()
    }
    // Omega conteúdo (área 06, P0-1): o diálogo "Editar texto" virou o MODO DE TEXTO —
    // a faixa de entrada de 60 pt no painel grande, a barra de estilo no topo com o ✓.
    func testTextModeKeepsTheStripAboveKeyboardAndTypesLive() throws {
        let before = try launch("text-edit-2d")
        let input = app.textViews["text.edit.input"].firstMatch
        let done = app.buttons["text.style.done"].firstMatch
        XCTAssertTrue(input.waitForExistence(timeout: 8))
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 8))
        dismissTypingIntroductionIfNeeded()
        XCTAssertTrue(input.isHittable, "The input strip must stay visible above the keyboard")
        XCTAssertEqual(app.buttons.matching(identifier: "text.style.done").count, 1)
        input.typeText(String(repeating: "Aurea line\n", count: 32))
        func checkStrip() {
            XCTAssertLessThanOrEqual(input.frame.height, 61, "Long content scrolls inside the 60 pt strip")
            XCTAssertTrue(done.isHittable, "The style bar keeps Done available with the keyboard")
            let keyboard = app.keyboards.firstMatch
            if keyboard.exists { XCTAssertLessThanOrEqual(input.frame.maxY, keyboard.frame.minY + 1) }
        }
        checkStrip()
        XCUIDevice.shared.orientation = .landscapeLeft
        let oriented = NSPredicate { _, _ in self.app.frame.width > self.app.frame.height }
        expectation(for: oriented, evaluatedWith: app)
        waitForExpectations(timeout: 8)
        checkStrip()
        done.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: input)], timeout: 3), .completed,
                       "Done leaves the text mode")
        XCTAssertEqual(try snapshot().layerCount, before.layerCount)
    }
    func testText3DEmptyContentKeepsTheModeOpenWithoutAllowingDone() throws {
        _ = try launch("text-edit-3d")
        let input = app.textViews["text.edit.input"].firstMatch
        let done = app.buttons["text.style.done"].firstMatch
        XCTAssertTrue(input.waitForExistence(timeout: 8))
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 8))
        dismissTypingIntroductionIfNeeded()
        // The add-text flow selects all initial content on focus.
        input.typeText(XCUIKeyboardKey.delete.rawValue)
        XCTAssertFalse(done.isEnabled, "The engine's nonempty 3D text contract is preserved")
        input.typeText("A")
        XCTAssertTrue(done.isEnabled)
        done.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: input)], timeout: 3), .completed)
    }
    // Omega conteúdo (área 06): par do OmegaContentEditorsTest do Android.
    func testDrawingEditorKeepsTheChosenToolAndCommitsAStroke() throws {
        let before = try launch("content-drawing")
        XCTAssertTrue(app.otherElements["draw.panel"].firstMatch.waitForExistence(timeout: 8))
        let eraser = app.buttons["draw.tool.eraser"].firstMatch
        let pen = app.buttons["draw.tool.pen"].firstMatch
        XCTAssertTrue(eraser.waitForExistence(timeout: 5))
        eraser.tap()
        XCTAssertTrue(eraser.isSelected)
        pen.tap()
        XCTAssertTrue(pen.isSelected)
        let surface = app.otherElements["stage.drawing"].firstMatch
        XCTAssertTrue(surface.waitForExistence(timeout: 5))
        let revision = try snapshot().modelRevision ?? 0
        surface.coordinate(withNormalizedOffset: CGVector(dx: 0.4, dy: 0.4))
            .press(forDuration: 0.05, thenDragTo: surface.coordinate(withNormalizedOffset: CGVector(dx: 0.6, dy: 0.55)))
        _ = try awaitSnapshot("The stroke reaches the engine") { ($0.modelRevision ?? 0) > revision }
        XCTAssertEqual(try snapshot().layerCount, before.layerCount, "Strokes are groups of the same drawing layer")
        let animate = app.buttons["draw.progress.open"].firstMatch
        XCTAssertTrue(animate.waitForExistence(timeout: 5))
        animate.tap()
        let progress = effectCardId("aurea.draw.drawing_progress")
        XCTAssertTrue(app.descendants(matching: .any)["effects.settings.\(progress)"].firstMatch.waitForExistence(timeout: 5))
    }
    func testEditPointsModeSegmentAndTrackpadPlacePoints() throws {
        _ = try launch("content-points")
        XCTAssertTrue(app.otherElements["points.panel"].firstMatch.waitForExistence(timeout: 8))
        app.buttons["points.mode.keys"].firstMatch.tap()
        XCTAssertTrue(app.otherElements["points.key"].firstMatch.waitForExistence(timeout: 3) || app.buttons["points.key"].firstMatch.exists)
        app.buttons["points.mode.points"].firstMatch.tap()
        XCTAssertTrue(app.otherElements["points.contours"].firstMatch.waitForExistence(timeout: 3) || app.buttons["points.contours"].firstMatch.exists)
        let trackpad = app.buttons["points.trackpad"].firstMatch.exists ? app.buttons["points.trackpad"].firstMatch : app.otherElements["points.trackpad"].firstMatch
        XCTAssertTrue(trackpad.waitForExistence(timeout: 3))
        let revision = try snapshot().modelRevision ?? 0
        // Contorno vazio: arrastar posiciona o ponto pendente; tocar fixa.
        trackpad.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
            .press(forDuration: 0.05, thenDragTo: trackpad.coordinate(withNormalizedOffset: CGVector(dx: 0.7, dy: 0.6)))
        trackpad.tap()
        _ = try awaitSnapshot("The trackpad tap appends the pending point") { ($0.modelRevision ?? 0) > revision }
    }
    func testDoubleTapOnTheSelectedTextOpensTheTextMode() throws {
        _ = try launch("text-2d")
        XCTAssertFalse(app.textViews["text.edit.input"].firstMatch.exists)
        stage.doubleTap()
        let input = app.textViews["text.edit.input"].firstMatch
        XCTAssertTrue(input.waitForExistence(timeout: 5), "A double tap on the selected text enters the text mode")
        app.buttons["text.style.done"].firstMatch.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: input)], timeout: 3), .completed)
    }
    func testProjectV47ReopensFromHomeAndClearsScopedLoadErrors() throws {
        let initial = try launch("project-roundtrip-v47")
        let probe = try XCTUnwrap(initial.projectProbe)
        XCTAssertEqual(probe.formatVersion, 47, "Exercise the real native writer, without rewriting its file header")
        XCTAssertTrue(probe.missingRejected)
        XCTAssertGreaterThan(probe.missingCode, 0)
        XCTAssertFalse(probe.missingDetail.isEmpty)
        XCTAssertTrue(probe.reopened && probe.successClearedError)
        let title = try XCTUnwrap(initial.projectName)
        let file = try XCTUnwrap(initial.projectFile)
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        _ = try awaitSnapshot("Selection cleared before leaving the project") { $0.selectionCount == 0 }
        let projects = app.buttons["Projects"].firstMatch
        XCTAssertTrue(projects.waitForExistence(timeout: 5) && projects.isHittable)
        projects.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: stage)], timeout: 8), .completed)
        let cardTitle = app.staticTexts[title].firstMatch
        XCTAssertTrue(cardTitle.waitForExistence(timeout: 8) && cardTitle.isHittable, "The saved project must appear on Home")
        cardTitle.tap()
        XCTAssertTrue(stage.waitForExistence(timeout: 10), "Opening the actual Home card must enter the editor")
        let reopened = try awaitSnapshot("Home opens the saved v47 project") {
            $0.projectFile == file && $0.layerCount == initial.layerCount
                && $0.compositionWidth == initial.compositionWidth && $0.compositionHeight == initial.compositionHeight
        }
        XCTAssertEqual(reopened.previewLastError, 0)
        XCTAssertEqual(reopened.missingAssets, 0)
        XCTAssertEqual(app.state, .runningForeground)
    }

    func testVoicePanelShowsItsBodyAndCancelsWithoutRequestingMicrophone() throws {
        let initial = try launch("layer-dock")
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        let audio = app.buttons["addBar.Audio"].firstMatch
        XCTAssertTrue(audio.waitForExistence(timeout: 5)); audio.tap()
        let voice = app.buttons["add.voice"].firstMatch
        XCTAssertTrue(voice.waitForExistence(timeout: 5) && voice.isHittable); voice.tap()
        let panel = app.descendants(matching: .any)["voice.panel"].firstMatch
        let cancel = app.buttons["voice.cancel"].firstMatch
        XCTAssertTrue(panel.waitForExistence(timeout: 5))
        XCTAssertGreaterThan(panel.frame.height, 100, "The restored tool must show its body, not only a close tab")
        XCTAssertLessThanOrEqual(panel.frame.width, min(560, app.frame.width) + 1)
        XCTAssertTrue(cancel.waitForExistence(timeout: 5) && cancel.isHittable)
        let permission = app.staticTexts["voice.permission.text"].firstMatch
        let record = app.buttons["voice.record"].firstMatch
        XCTAssertTrue(permission.exists || record.exists, "The microphone explanation or recording controls must be visible")
        if permission.exists { XCTAssertTrue(permission.isHittable) }
        else { XCTAssertTrue(record.isHittable && app.staticTexts["voice.timer"].firstMatch.exists) }
        cancel.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: panel)], timeout: 5), .completed)
        XCTAssertEqual(try snapshot().layerCount, initial.layerCount)
    }

    func testRasterExtrusionPanelEditsNativeDepthAndUndoes() throws {
        _ = try launch("effects")
        openEffectsBrowserIfNeeded()
        let search = app.buttons["effects.search"].firstMatch
        XCTAssertTrue(search.waitForExistence(timeout: 5) && search.isHittable); search.tap()
        let field = app.textFields["effects.search.field"].firstMatch
        XCTAssertTrue(field.waitForExistence(timeout: 5)); field.tap(); field.typeText("3D Extrusion")
        let result = app.buttons["effects.result.\(effectCardId("aurea.generate.raster_extrude"))"].firstMatch
        XCTAssertTrue(result.waitForExistence(timeout: 5) && result.isHittable); result.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: field)], timeout: 8), .completed)
        let initial = try awaitSnapshot("The extrusion card adds its real native effect") { $0.effectCount == 1 && ($0.rasterDepth ?? -1) >= 0 }
        let effect = try XCTUnwrap(initial.rasterEffectId)
        let depth = try XCTUnwrap(initial.rasterDepth)
        XCTAssertEqual(depth, 32, accuracy: 0.001)
        let row = app.descendants(matching: .any)["effects.expand.\(effectCardId("aurea.generate.raster_extrude"))"].firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 5)); row.tap()
        let ruler = app.descendants(matching: .any).matching(NSPredicate(format: "identifier == %@ OR identifier == %@",
            "effects.ruler.\(effect).0", "effects.slider.\(effect).0")).firstMatch
        let stack = app.descendants(matching: .any)["effects.settings.\(effectCardId("aurea.generate.raster_extrude"))"].firstMatch
        XCTAssertTrue(stack.waitForExistence(timeout: 5))
        XCTAssertTrue(ruler.waitForExistence(timeout: 5) && ruler.isHittable, "The tool body must contain an editable depth ruler")
        XCTAssertGreaterThan(ruler.frame.height, 20)
        ruler.coordinate(withNormalizedOffset: CGVector(dx: 0.25, dy: 0.5))
            .press(forDuration: 0.05, thenDragTo: ruler.coordinate(withNormalizedOffset: CGVector(dx: 0.8, dy: 0.5)))
        _ = try awaitSnapshot("Dragging the visible ruler changes core depth") { abs(($0.rasterDepth ?? -1) - depth) > 1 }
        try undo()
        _ = try awaitSnapshot("One undo restores the depth edit and preserves the effect") { $0.effectCount == 1 && abs(($0.rasterDepth ?? -1) - depth) < 0.001 }
    }

    func testTextPlainTextExportAt1080p() throws {
        try assertTextExport("simple-text-export")
    }
    func testTextTextExportsConsecutivelyAtMultipleResolutions() throws {
        let initial = try launch("multiple-text-exports")
        XCTAssertEqual(initial.compositionWidth, 1920)
        XCTAssertEqual(initial.compositionHeight, 1080)
        let back = app.buttons["Back (clear the selection)"].firstMatch
        XCTAssertTrue(back.waitForExistence(timeout: 5)); back.tap()
        // Keep one application/engine/project alive. A relaunch would hide
        // leaked encoder references or an export context left in a busy state.
        for resolution in ["480p", "720p", "1080p", "1080p"] {
            try assertCurrentProjectExports(resolution: resolution)
            let close = app.buttons["Close"].firstMatch
            XCTAssertTrue(close.waitForExistence(timeout: 5)); close.tap()
            XCTAssertTrue(app.buttons["Export"].firstMatch.waitForExistence(timeout: 5))
        }
    }
    func testTextVideoWithTextExportsAt1080p() throws {
        try assertTextExport("video-text-export")
    }
    /// Omega exportação (bug 1 da 0.3.4: "quadro e sequência saem como MP4"): o
    /// item escolhido na lista termina no formato dele (título do resultado).
    func testFrameAndSequenceExportKeepTheChosenType() throws {
        _ = try launch("video-text-export")
        let back = app.buttons["Back (clear the selection)"].firstMatch
        XCTAssertTrue(back.waitForExistence(timeout: 5)); back.tap()
        for (item, title) in [("frame", "Image ready"), ("sequence", "Sequence ready")] {
            let openExport = app.buttons["Export"].firstMatch
            XCTAssertTrue(openExport.waitForExistence(timeout: 5)); openExport.tap()
            let option = app.buttons["export.option.\(item)"].firstMatch
            XCTAssertTrue(option.waitForExistence(timeout: 5)); option.tap()
            let start = app.buttons["export.go"].firstMatch
            XCTAssertTrue(start.waitForExistence(timeout: 5)); start.tap()
            let ready = app.descendants(matching: .any)["export.result"].firstMatch
            let allow = XCUIApplication(bundleIdentifier: "com.apple.springboard").buttons["Allow"].firstMatch
            let deadline = Date().addingTimeInterval(300)
            while !ready.exists && Date() < deadline {
                if allow.exists { allow.tap() }
                _ = ready.waitForExistence(timeout: 2)
            }
            XCTAssertTrue(ready.exists, "\(item): the export never reached the done screen")
            XCTAssertTrue(app.staticTexts[title].exists, "\(item): the result is not \(title)")
            XCTAssertFalse(app.staticTexts["Video ready"].exists, "\(item) came out as a video")
            let close = app.buttons["export.result.close"].firstMatch
            XCTAssertTrue(close.waitForExistence(timeout: 5)); close.tap()
        }
    }
    private func assertTextExport(_ scene: String) throws {
        let snapshot = try launch(scene)
        XCTAssertEqual(snapshot.compositionWidth, 1920)
        XCTAssertEqual(snapshot.compositionHeight, 1080)
        // Barra de cima (redesenho 2026-09-29): exportar mora na barra do PROJETO,
        // que aparece ao tirar a seleção.
        let back = app.buttons["Back (clear the selection)"].firstMatch
        XCTAssertTrue(back.waitForExistence(timeout: 5)); back.tap()
        try assertCurrentProjectExports(resolution: "1080p")
    }
    private func assertCurrentProjectExports(resolution: String) throws {
        let openExport = app.buttons["Export"].firstMatch
        XCTAssertTrue(openExport.waitForExistence(timeout: 5)); openExport.tap()
        // Omega adicionar (área 08, P0-8): a página "Exportar e compartilhar" — o
        // Vídeo escolhido mostra a resolução embutida (caixa + menu ancorado).
        let video = app.buttons["export.option.video"].firstMatch
        XCTAssertTrue(video.waitForExistence(timeout: 5)); video.tap()
        let dropdown = app.descendants(matching: .any)["export.option.video.resolution"].firstMatch
        XCTAssertTrue(dropdown.waitForExistence(timeout: 5)); dropdown.tap()
        let side = ["480p": "480", "720p": "720", "1080p": "1080", "2K": "1440", "4K": "2160"][resolution] ?? "1080"
        let resolutionOption = app.descendants(matching: .any)["export.option.video.resolution.\(side)"].firstMatch
        XCTAssertTrue(resolutionOption.waitForExistence(timeout: 5))
        XCTAssertTrue(resolutionOption.isEnabled, "The test resolution must be available")
        resolutionOption.tap()
        let start = app.buttons["export.go"].firstMatch
        XCTAssertTrue(start.waitForExistence(timeout: 5))
        start.tap()
        // Fim do render: o app pede "Adicionar a Fotos" (PHPhotoLibrary .addOnly,
        // publishExportToPhotos) e só mostra "Vídeo pronto" depois da resposta.
        // O alerta é do SpringBoard; esperar o texto não o dispensa (CI 2136/2137:
        // render a 100% em ~10 s e o teste parado no alerta por 300 s).
        let ready = app.descendants(matching: .any)["export.result"].firstMatch
        let allow = XCUIApplication(bundleIdentifier: "com.apple.springboard").buttons["Allow"].firstMatch
        let deadline = Date().addingTimeInterval(300)
        while !ready.exists && Date() < deadline {
            let exportError = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "Could not export:")).firstMatch
            if exportError.exists {
                XCTFail("Native export failed: \(exportError.label)")
                return
            }
            if allow.exists { allow.tap() }
            _ = ready.waitForExistence(timeout: 2)
        }
        XCTAssertTrue(ready.exists, "The export never reached the done screen")
        // O player está na página do resultado (o "Abrir" saiu): Salvar e Compartilhar.
        XCTAssertTrue(app.staticTexts["Video ready"].exists)
        XCTAssertTrue(app.buttons["export.result.share"].isEnabled)
        XCTAssertTrue(app.buttons["export.result.save"].exists)
    }

    func testTransformExpressionExplainsWhyPositionIsControlled() throws {
        let before = try launch("transform-expression")
        let notice = app.staticTexts["transform.expression.controlled"].firstMatch
        XCTAssertTrue(notice.waitForExistence(timeout: 5))
        XCTAssertTrue(notice.label.contains("expression"))
        XCTAssertEqual(before.detail.position[0], 540, accuracy: 0.01)
        XCTAssertEqual(before.detail.position[1], 515, accuracy: 0.01)
        let pad = app.descendants(matching: .any)["transform.move.pad"].firstMatch
        XCTAssertTrue(pad.waitForExistence(timeout: 5)); XCTAssertTrue(pad.isHittable)
        pad.coordinate(withNormalizedOffset: CGVector(dx: 0.4, dy: 0.5))
            .press(forDuration: 0.05, thenDragTo: pad.coordinate(withNormalizedOffset: CGVector(dx: 0.7, dy: 0.65)))
        let after = try snapshot()
        XCTAssertEqual(after.detail.position[0], 540, accuracy: 0.01)
        XCTAssertEqual(after.detail.position[1], 515, accuracy: 0.01)
        XCTAssertTrue(notice.exists)
        // The notice points to the existing expression editor; it must remain
        // possible to change/disable the expression instead of removing it on drag.
        let edit = app.buttons["Add expression"].firstMatch
        XCTAssertTrue(edit.waitForExistence(timeout: 5))
        edit.tap()
        XCTAssertTrue(app.staticTexts["[540, 515]"].exists || app.textViews.firstMatch.waitForExistence(timeout: 5))
        let close = app.buttons["expression.close"]
        let apply = app.buttons["expression.apply"]
        XCTAssertTrue(close.waitForExistence(timeout: 5))
        XCTAssertTrue(apply.exists)
        let editor = app.textViews.firstMatch
        XCTAssertTrue(editor.waitForExistence(timeout: 5))
        editor.tap()
        editor.typeText(" ")
        XCTAssertTrue(close.isHittable)
        XCTAssertTrue(apply.isHittable)
        close.tap()
        XCTAssertTrue(close.waitForNonExistence(timeout: 5))
    }

    func testPausedPreviewPreparesFutureFramesBeforePlay() throws {
        let initial = try launch("transform-expression")
        XCTAssertEqual(initial.playing, 0)
        let frame = initial.corePlayhead
        let warmed = try awaitSnapshot("Paused native rendering prepares complete future frames", timeout: 15) {
            $0.playing == 0 && $0.corePlayhead == frame && ($0.previewBufferRanges ?? []).contains {
                $0.count == 2 && $0[0] == frame && $0[1] >= frame + 2
            }
        }
        let ranges = try XCTUnwrap(warmed.previewBufferRanges)
        XCTAssertLessThanOrEqual(ranges.reduce(Int64(0)) { $0 + $1[1] - $1[0] }, 30)
        let picture = XCTAttachment(screenshot: stage.screenshot())
        picture.name = "Paused picture after native idle preparation"
        picture.lifetime = .keepAlways; add(picture)
        RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        let still = try snapshot()
        XCTAssertEqual(still.corePlayhead, frame)
        XCTAssertEqual(still.playing, 0)
        let play = app.buttons["Play · hold to repeat"].firstMatch
        XCTAssertTrue(play.waitForExistence(timeout: 5)); play.tap()
        _ = try awaitSnapshot("Play advances using the prepared native preview", timeout: 5) {
            $0.playing != 0 && $0.corePlayhead > frame
        }
        let pause = app.buttons["Pause"].firstMatch
        XCTAssertTrue(pause.waitForExistence(timeout: 5)); pause.tap()
        _ = try awaitSnapshot("Pause remains responsive after idle preparation") { $0.playing == 0 }
    }

    func testExactCaptureRestartsCompletedPausedCache() throws {
        _ = try launch("transform-expression")
        // Reach the project toolbar before filling the window: selection and
        // panel changes must not be mistaken for a capture-triggered refill.
        for _ in 0..<2 {
            if app.buttons["Export"].firstMatch.exists { break }
            // The expression fixture starts inside the movement panel. Close
            // that visible panel before clearing the selected layer.
            let panelBack = app.buttons["Back to the layer tools"].firstMatch
            let back = panelBack.exists ? panelBack
                : app.buttons["Back (clear the selection)"].firstMatch
            XCTAssertTrue(back.waitForExistence(timeout: 5)); back.tap()
        }
        let openExport = app.buttons["Export"].firstMatch
        XCTAssertTrue(openExport.waitForExistence(timeout: 5)); XCTAssertTrue(openExport.isHittable)
        let initial = try snapshot()
        XCTAssertEqual(initial.playing, 0)
        let frame = initial.corePlayhead
        let revision = try XCTUnwrap(initial.modelRevision)
        func completeWindow(_ state: Snapshot) -> Bool {
            guard let flags = state.previewBufferStatus, let duration = state.compositionDuration,
                  duration > frame, flags & 0xc000_0000 == 0 else { return false }
            let target = min(Int64((flags >> 8) & 0xff), duration - frame)
            return target > 0 && Int64(flags & 0xff) >= target
                && (state.previewBufferRanges ?? []).contains { $0.count == 2 && $0[0] == frame && $0[1] >= frame + target }
        }
        var lastWindow: [[Int64]] = []
        var unchangedSince = Date()
        let filled = try awaitSnapshot("Paused cache fills the native budgeted window and stops changing", timeout: 30) { state in
            guard state.playing == 0, state.corePlayhead == frame, state.modelRevision == revision,
                  completeWindow(state) else { unchangedSince = Date(); return false }
            let ranges = state.previewBufferRanges ?? []
            if ranges != lastWindow { lastWindow = ranges; unchangedSince = Date(); return false }
            return Date().timeIntervalSince(unchangedSince) >= 0.75
        }
        let window = try XCTUnwrap(filled.previewBufferRanges)
        XCTAssertFalse(window.isEmpty)
        attach("Completed paused native cache before exact capture", stage.value as? String ?? "missing")
        try assertVisibleVideoPreview("Completed paused text picture before capture")

        // ExportView.task calls capturePreviewFrame(640) with its default
        // previewQuality=false: the real captureFrame path, not a screenshot
        // or a preview-quality proxy. Do not start an encoder or send Play/Seek.
        openExport.tap()
        let thumbnail = app.descendants(matching: .any)["Preview"].firstMatch
        XCTAssertTrue(thumbnail.waitForExistence(timeout: 5))
        let deadline = Date().addingTimeInterval(30)
        var exactThumbnailReady = false
        repeat {
            if let measured = try? previewPixelMetrics(thumbnail), measured.bright > 5,
               measured.dark > 100, measured.green < measured.pixels / 5 {
                exactThumbnailReady = true; break
            }
            RunLoop.current.run(until: Date().addingTimeInterval(0.1))
        } while Date() < deadline
        XCTAssertTrue(exactThumbnailReady, "The exact native thumbnail never replaced the muted placeholder")
        try assertVisiblePreviewPixels("Exact native capture thumbnail", element: thumbnail)
        let close = app.buttons["Close"].firstMatch
        XCTAssertTrue(close.waitForExistence(timeout: 5)); XCTAssertTrue(close.isHittable); close.tap()
        let rebuilt = try awaitSnapshot("Returning from exact capture rebuilds the same complete paused cache", timeout: 30) {
            $0.playing == 0 && $0.corePlayhead == frame && $0.modelRevision == revision
                && completeWindow($0) && $0.previewBufferRanges == window
        }
        XCTAssertEqual(rebuilt.previewLastError, 0)
        try assertVisibleVideoPreview("Paused picture after exact capture and cache refill")
        RunLoop.current.run(until: Date().addingTimeInterval(0.75))
        let stable = try snapshot()
        XCTAssertEqual(stable.playing, 0); XCTAssertEqual(stable.corePlayhead, frame)
        XCTAssertEqual(stable.modelRevision, revision); XCTAssertEqual(stable.previewBufferRanges, window)
        attach("Rebuilt paused native cache after exact capture", stage.value as? String ?? "missing")
    }

    func testPreviewBufferStatusAndPauseRemainAvailable() throws {
        _ = try launch("transform-expression")
        let play = app.buttons["Play · hold to repeat"].firstMatch
        XCTAssertTrue(play.waitForExistence(timeout: 5)); play.tap()
        let pause = app.buttons["Pause"].firstMatch
        XCTAssertTrue(pause.waitForExistence(timeout: 5))
        let buffer = app.descendants(matching: .any)["preview.buffer.status"].firstMatch
        XCTAssertTrue(buffer.waitForExistence(timeout: 5))
        XCTAssertFalse(buffer.label.isEmpty)
        let cached = try awaitSnapshot("The timeline receives real composed-frame ranges") {
            !($0.previewBufferRanges ?? []).isEmpty
        }
        let ranges = try XCTUnwrap(cached.previewBufferRanges)
        XCTAssertTrue(ranges.allSatisfy { $0.count == 2 && $0[0] >= 0 && $0[1] > $0[0] })
        XCTAssertLessThanOrEqual(ranges.reduce(Int64(0)) { $0 + $1[1] - $1[0] }, 30)
        XCTAssertTrue(app.staticTexts["timeline.preview.buffer"].firstMatch.waitForExistence(timeout: 5))
        pause.tap()
        let paused = try awaitSnapshot("Pause cancels playback or pending buffer startup") { $0.playing == 0 }
        // Give any queued preparation time to finish: it must not restart playback.
        RunLoop.current.run(until: Date().addingTimeInterval(1))
        let later = try snapshot()
        XCTAssertEqual(later.playing, 0)
        XCTAssertEqual(later.corePlayhead, paused.corePlayhead)
    }

    func testText3DAnimatorRailOpensTheSelectedWiggleCurve() throws {
        _ = try launch("animator-curve-rail")
        let curve = app.buttons["Edit the property curve"].firstMatch
        XCTAssertTrue(curve.waitForExistence(timeout: 5)); XCTAssertTrue(curve.isEnabled)
        curve.tap()
        _ = try awaitSnapshot("Animator rail opens Wiggle Y, not the layer transform") {
            $0.sheet == "curve" && $0.curveProperty == 40 && $0.curveParam == 13
        }
        // Omega painel (P1-11): o grupo "Saltos" aplica o Quique (a 1ª vaga dele).
        let bounce = app.buttons["curve.category.bounces"].firstMatch
        XCTAssertTrue(bounce.waitForExistence(timeout: 5)); bounce.tap()
        _ = try awaitSnapshot("Animator curve accepts bounce easing") {
            $0.curveKeys.contains { $0.property == 40 && $0.time == 0 && $0.interpolation == 7 }
        }
    }

    func testMaskOpacityOpensItsOwnAnimatedCurve() throws {
        _ = try launch("mask-animation")
        // Redesenho (13/11/2026): a máscara aberta tem abas Forma · Modo · Borda; na Borda,
        // tocar no rótulo escolhe a linha e a Curva do trilho abre a curva dela.
        let border = app.buttons["panel.tab.2"].firstMatch
        XCTAssertTrue(border.waitForExistence(timeout: 5)); border.tap()
        let row = app.descendants(matching: .any).matching(NSPredicate(format: "identifier MATCHES %@", "mask\\.[0-9]+\\.param\\.2")).firstMatch
        let scroll = app.scrollViews.firstMatch
        for _ in 0..<6 {
            if row.exists && row.isHittable { break }
            scroll.swipeUp()
        }
        XCTAssertTrue(row.isHittable)
        row.coordinate(withNormalizedOffset: CGVector(dx: 0.12, dy: 0.5)).tap()
        let curve = app.buttons["panel.rail.curve"].firstMatch
        XCTAssertTrue(curve.waitForExistence(timeout: 5))
        XCTAssertTrue(curve.isEnabled); curve.tap()
        let opened = try awaitSnapshot("Mask opacity has its own editable curve") { $0.curveProperty == 43 && $0.curveParam == 2 }
        XCTAssertEqual(opened.curveKeys.count, 2)
        XCTAssertEqual(opened.curveKeys.first?.value ?? -1, 1, accuracy: 0.001)
        XCTAssertEqual(opened.curveKeys.last?.value ?? -1, 0.25, accuracy: 0.001)
    }

    func testTextAnimatorMovesToEffectsWithoutDeletingThePreset() throws {
        let before = try launch("text-animator-editing")
        XCTAssertEqual(before.textAnimatorCount, 1)
        XCTAssertFalse(app.buttons["text.anim.0.duplicate"].exists)
        let add = app.buttons["text.animator.add"].firstMatch
        XCTAssertTrue(add.waitForExistence(timeout: 5)); add.tap()
        let added = try awaitSnapshot("Text animation opens in the real effect stack") { $0.effectCount == before.effectCount + 1 }
        XCTAssertEqual(added.textAnimatorCount, before.textAnimatorCount)
        // Omega efeitos (P0-3): o pedido explícito abre os controles do animador sobre a lista.
        XCTAssertTrue(app.descendants(matching: .any)["effects.settings.\(effectCardId("aurea.text.animator"))"].firstMatch.waitForExistence(timeout: 5))
        // Only the open effect exposes its menu; the older Text Transform stays closed.
        XCTAssertTrue(app.buttons["effects.more.\(effectCardId("aurea.text.animator"))"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["effects.more.\(effectCardId("aurea.text.transform"))"].exists)
        try undo()
        let undone = try awaitSnapshot("Undo removes the effect and preserves the existing preset") { $0.effectCount == before.effectCount }
        XCTAssertEqual(undone.textAnimatorCount, before.textAnimatorCount)
    }

    /// "Text Transform não funciona" (iOS): a ficha da Animação põe o efeito, o
    /// cartão abre com os controles e arrastar Deslocamento X e depois Y muda o
    /// valor NO MOTOR — e o Y não desfaz o X (a releitura velha logo depois de
    /// escrever mandava o ponto antigo de volta).
    func testTextTransformChipAddsEffectAndOffsetDragsReachTheCore() throws {
        let before = try launch("text-transform")
        XCTAssertEqual(before.effectCount, 0)
        let add = app.buttons["text.transform.add"].firstMatch
        XCTAssertTrue(add.waitForExistence(timeout: 5)); add.tap()
        let added = try awaitSnapshot("Text Transform enters the stack") { $0.effectCount == 1 && ($0.textTransformOffset?.count ?? 0) == 2 }
        XCTAssertEqual(added.textTransformOffset ?? [], [0, 0])
        // Omega efeitos (P0-3/P1-3): os controles abertos sobre a lista; o ponto é a
        // linha `effects.vector.<e>.5` com a régua do eixo escolhido e as caixas X/Y
        // (`effects.axis.<e>.5.<c>`): tocar na caixa escolhe o eixo da régua.
        let stack = app.descendants(matching: .any)["effects.settings.body"].firstMatch
        XCTAssertTrue(stack.waitForExistence(timeout: 5))
        func ruler(_ component: Int) throws -> XCUIElement {
            let row = app.descendants(matching: .any).matching(NSPredicate(format: "identifier MATCHES %@", "effects\\.vector\\.[0-9]+\\.5")).firstMatch
            XCTAssertTrue(row.waitForExistence(timeout: 5), "Offset row of the open Text Transform controls")
            // Full swipes can jump past the next 57pt row in the compact panel.
            // Use its actual position and reverse direction after overscroll.
            for _ in 0..<10 {
                let viewport = stack.frame.insetBy(dx: 8, dy: 12)
                let center = CGPoint(x: row.frame.midX, y: row.frame.midY)
                if row.isHittable && viewport.contains(center) { break }
                let distance = row.frame.midY - viewport.midY
                let travel = min(viewport.height * 0.35, max(24, abs(distance)))
                let start = stack.coordinate(withNormalizedOffset: CGVector(dx: 0.96, dy: 0.5))
                start.press(forDuration: 0.05, thenDragTo: start.withOffset(CGVector(dx: 0, dy: distance > 0 ? -travel : travel)), withVelocity: .slow, thenHoldForDuration: 0.1)
            }
            XCTAssertTrue(row.isHittable)
            XCTAssertTrue(stack.frame.contains(CGPoint(x: row.frame.midX, y: row.frame.midY)))
            let axis = app.descendants(matching: .any).matching(NSPredicate(format: "identifier MATCHES %@", "effects\\.axis\\.[0-9]+\\.5\\.\(component)")).firstMatch
            XCTAssertTrue(axis.waitForExistence(timeout: 5) && axis.isHittable, "Axis box \(component) of the offset row")
            // A régua nasce no eixo X; o 2º toque no eixo já escolhido abriria o teclado.
            if component > 0 { axis.tap() }
            let bar = app.descendants(matching: .any).matching(NSPredicate(format: "identifier MATCHES %@", "effects\\.vector\\.[0-9]+\\.5\\.ruler")).firstMatch
            XCTAssertTrue(bar.waitForExistence(timeout: 5) && bar.isHittable, "Ruler of the offset row")
            return bar
        }
        let x = try ruler(0)
        x.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
            .press(forDuration: 0.05, thenDragTo: x.coordinate(withNormalizedOffset: CGVector(dx: 0.05, dy: 0.5)))
        let movedX = try awaitSnapshot("Offset X reaches the core") { abs($0.textTransformOffset?.first ?? 0) > 1 }
        let xValue = movedX.textTransformOffset?.first ?? 0
        let y = try ruler(1)
        y.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
            .press(forDuration: 0.05, thenDragTo: y.coordinate(withNormalizedOffset: CGVector(dx: 0.95, dy: 0.5)))
        let movedY = try awaitSnapshot("Offset Y reaches the core") { abs(($0.textTransformOffset ?? [0, 0]).last ?? 0) > 1 }
        XCTAssertEqual(movedY.textTransformOffset?.first ?? 0, xValue, accuracy: 0.01, "Writing Y must keep the X already written")
        try undo()
        _ = try awaitSnapshot("Undo restores Offset Y") { abs(($0.textTransformOffset ?? [1, 1]).last ?? 1) < 0.01 }
    }

    /// "Só dá pra usar 3 objetos nulos": quatro nulos a mais pela barra de
    /// adicionar, todos na lista, cada um com nome próprio.
    func testManyNullsFromTheAddBarAreAllCreatedWithDistinctNames() throws {
        let before = try launch("null-add")
        var count = before.layerCount
        for _ in 0..<4 {
            let back = app.buttons["Back (clear the selection)"].firstMatch
            if back.waitForExistence(timeout: 3) && back.isHittable { back.tap() }
            let element = app.buttons["addBar.Element"].firstMatch
            XCTAssertTrue(element.waitForExistence(timeout: 5)); element.tap()
            let null = app.buttons["Null"].firstMatch
            XCTAssertTrue(null.waitForExistence(timeout: 5)); null.tap()
            let expected = count + 1
            _ = try awaitSnapshot("Null \(expected) is created") { $0.layerCount == expected }
            count = expected
        }
        let after = try awaitSnapshot("Five nulls listed") { $0.layerCount == 5 && ($0.layerNames?.count ?? 0) == 5 }
        XCTAssertEqual(Set(after.layerNames ?? []).count, 5, "Each null has its own name: \(after.layerNames ?? [])")
        XCTAssertEqual(Set(after.layerOrder).count, 5)
    }

    /// "Vincula mas não mexe" / "o nulo normal faz o objeto sair da cena":
    /// o texto ligado ao 4º nulo não pula ao ganhar o pai e segue o arrasto do nulo no palco.
    func testTextLinkedToFourthNullStaysPutAndFollowsTheNullDrag() throws {
        let before = try launch("null-link")
        XCTAssertEqual(before.layerCount, 5)
        let parents = before.layerParents ?? []
        guard let child = parents.firstIndex(where: { $0 != 0 }), let centers = before.layerCenters,
              centers.indices.contains(child), centers[child].count == 2 else {
            XCTFail("Text is linked to a null: \(parents)"); throw ProbeError.missing
        }
        XCTAssertEqual(parents[child], before.primaryID, "Linked to the selected (4th) null")
        // Não pulou: o texto nasceu no centro da composição e continua lá.
        XCTAssertEqual(centers[child][0], before.compositionWidth / 2, accuracy: 2)
        XCTAssertEqual(centers[child][1], before.compositionHeight / 2, accuracy: 2)
        let start = bodyCenter(before)
        let end = CGPoint(x: start.x + 50, y: start.y + 24)
        try requireInsideStage(start, end)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end), withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("Dragging the null moves it") {
            !$0.isManipulating && self.distance($0.detail.position, before.detail.position) > 1
        }
        let dx = moved.detail.position[0] - before.detail.position[0]
        let dy = moved.detail.position[1] - before.detail.position[1]
        guard let after = moved.layerCenters, after.indices.contains(child), after[child].count == 2 else {
            XCTFail("Child center missing"); throw ProbeError.missing
        }
        XCTAssertEqual(after[child][0] - centers[child][0], dx, accuracy: 1, "Child follows the null in X")
        XCTAssertEqual(after[child][1] - centers[child][1], dy, accuracy: 1, "Child follows the null in Y")
    }

    func testAndroidManualProjectOpensEditsAndPlaysAcrossCuts() throws {
        let before = try launch("manual-android-project")
        XCTAssertEqual(before.layerCount,14)
        XCTAssertEqual(before.markerCount,16)
        XCTAssertEqual(before.missingAssets,0,"The exact Android project must resolve its portable media on iOS")
        XCTAssertEqual(before.effectCount,6)
        try openCommandSearch("Chromatic Aberration")
        let effect = app.buttons.matching(NSPredicate(format:"identifier BEGINSWITH %@","command:effect:")).firstMatch
        XCTAssertTrue(effect.waitForExistence(timeout:5)); effect.tap()
        _ = try awaitSnapshot("Existing Android stack is editable on iOS") { $0.effectCount == 7 }
        let menu = app.buttons["effects.more.\(effectCardId("aurea.color.chromatic_aberration"))"].firstMatch
        XCTAssertTrue(menu.waitForExistence(timeout:5)); menu.tap()
        // Omega efeitos (P0-5): o ⋮ é um menu ancorado; "Copiar efeito" tem id.
        let copy = app.buttons["effects.menu.copy"].firstMatch
        XCTAssertTrue(copy.waitForExistence(timeout: 5)); copy.tap()
        try undo()
        _ = try awaitSnapshot("One undo preserves the imported six effects") { $0.effectCount == 6 }
        // Omega chrome (área 02, P0-6): Copiar e colar é o 6º botão da barra de
        // reprodução; "Colar efeitos" mora no grupo "Mais do AUREA" do popup.
        let clipboard = app.buttons["transport.copyPaste"].firstMatch
        XCTAssertTrue(clipboard.waitForExistence(timeout: 5)); clipboard.tap()
        let paste = app.buttons["copyPaste.more.pasteEffects"].firstMatch
        XCTAssertTrue(paste.waitForExistence(timeout: 5)); paste.tap()
        _ = try awaitSnapshot("Only the chosen effect is pasted, not the whole stack") { $0.effectCount == 7 }
        try undo()
        _ = try awaitSnapshot("Pasted effect is reversible") { $0.effectCount == 6 }
        let play = app.buttons["Play · hold to repeat"].firstMatch
        XCTAssertTrue(play.waitForExistence(timeout:5)); play.tap()
        _ = try awaitSnapshot("Shared project playback starts") { $0.playing != 0 }
        var passedCut = false
        for _ in 0..<15 {
            RunLoop.current.run(until:Date().addingTimeInterval(1))
            XCTAssertEqual(app.state,.runningForeground)
            let state = try snapshot()
            XCTAssertEqual(state.layerCount,14); XCTAssertEqual(state.markerCount,16)
            if state.corePlayhead > 190 { passedCut = true; break }
        }
        XCTAssertTrue(passedCut,"Composition must actually advance through multiple video cuts")
        let pause = app.buttons["Pause"].firstMatch
        XCTAssertTrue(pause.waitForExistence(timeout:5)); pause.tap()
        _ = try awaitSnapshot("Shared project pauses") { $0.playing == 0 }
    }

    func testRawPlaybackMatrixWithNativeDecodersAndAudio() throws {
        for name in ["h264-720p30", "h264-1080p30", "h264-1080p60", "hevc-1080p30", "h264-1080p-vfr"] {
            _ = try launch("raw-" + name)
            let play = app.buttons["Repeat on · hold to turn off"].firstMatch
            XCTAssertTrue(play.waitForExistence(timeout: 5)); play.tap()
            _ = try awaitSnapshot("RAW playback starts") { $0.playing != 0 }
            var records: [String] = []
            var positions: Set<Int64> = []
            var baseline: Double = 0
            for sample in 0..<12 {
                RunLoop.current.run(until: Date().addingTimeInterval(1))
                XCTAssertEqual(app.state, .runningForeground)
                let state = try snapshot()
                records.append(state.playbackReport + "\nfootprint=\(state.processFootprintBytes)")
                positions.insert(state.corePlayhead)
                XCTAssertNotEqual(state.playing, 0)
                if sample == 3 { baseline = state.processFootprintBytes }
                if sample > 3 { XCTAssertLessThan(state.processFootprintBytes, baseline + 120 * 1024 * 1024) }
            }
            attach("RAW matrix " + name, records.joined(separator: "\n---\n"))
            XCTAssertGreaterThan(positions.count, 8, "Playback must advance, not merely keep the process alive")
            XCTAssertTrue(records.last?.contains("AUREA RAW PLAYBACK TEST") == true)
            app.terminate()
        }
    }

    func testSelectedLayerCommandSearchRemainsAvailableAndAppliesEffect() throws {
        let before = try launch("transform")
        let section = app.otherElements["editor.sectionBar"].firstMatch
        if section.exists {
            let back = section.buttons.firstMatch
            XCTAssertTrue(back.isHittable); back.tap()
        }
        let search = app.buttons["commandSearchOpen"].firstMatch
        XCTAssertTrue(search.waitForExistence(timeout: 5)); XCTAssertTrue(search.isHittable)
        XCTAssertFalse(search.label.isEmpty)
        XCTAssertGreaterThanOrEqual(search.frame.width, 44)
        XCTAssertGreaterThanOrEqual(search.frame.height, 44)
        let selected = try snapshot()
        XCTAssertEqual(selected.selectionCount, 1)
        XCTAssertEqual(selected.primaryID, before.primaryID)
        // The top tenth lies inside the 44-point target and outside the small
        // magnifier glyph. Opening here checks the real hit region, not only AX.
        search.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.1)).tap()
        let field = app.textFields["commandSearchField"].firstMatch
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        XCTAssertTrue(field.isHittable)
        field.tap()
        field.typeText("glow")
        let effect = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "command:effect:")).firstMatch
        XCTAssertTrue(effect.waitForExistence(timeout: 5)); XCTAssertTrue(effect.isEnabled)
        effect.tap()
        _ = try awaitSnapshot("Selected layer search applies an effect without clearing its target") {
            $0.effectCount == before.effectCount + 1 && $0.selectionCount == 1 && $0.primaryID == before.primaryID
        }
    }

    func testCommandSearchFindsAccentlessActionAndUndoRefreshesMagneticMode() throws {
        _ = try launch("transform")
        let before = try snapshot()
        try openCommandSearch("magnetica")
        let action = app.buttons["command:magnetic"]
        XCTAssertTrue(action.waitForExistence(timeout: 5)); XCTAssertTrue(action.isEnabled)
        action.tap()
        _ = try awaitSnapshot("Magnetic mode changes in the model and core") {
            $0.editMode != before.editMode && $0.editMode == $0.coreEditMode
        }
        try undo()
        _ = try awaitSnapshot("Undo refreshes the iOS magnetic indicator") {
            $0.editMode == before.editMode && $0.editMode == $0.coreEditMode
        }
    }

    func testSpatialChannelEffectsAreIndependentStackEntries() throws {
        _ = try launch("transform")
        for name in ["RGB Split", "Chromatic Aberration"] {
            let before = try snapshot()
            try openCommandSearch(name)
            let effect = app.buttons.matching(NSPredicate(format:"identifier BEGINSWITH %@", "command:effect:")).firstMatch
            XCTAssertTrue(effect.waitForExistence(timeout:5)); XCTAssertTrue(effect.label.contains(name))
            effect.tap()
            _ = try awaitSnapshot("Spatial effect enters native stack") { $0.effectCount == before.effectCount+1 }
            try undo()
            _ = try awaitSnapshot("Undo removes the spatial effect") { $0.effectCount == before.effectCount }
        }
    }

    func testCommandSearchAppliesEffectAndKeepsFavoriteAcrossOpenings() throws {
        _ = try launch("transform")
        let before = try snapshot()
        try openCommandSearch("glow")
        let effect = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "command:effect:")).firstMatch
        XCTAssertTrue(effect.waitForExistence(timeout: 5)); XCTAssertTrue(effect.isEnabled)
        effect.tap()
        _ = try awaitSnapshot("Effect from universal search reaches the native stack") { $0.effectCount == before.effectCount + 1 }
        try undo()
        _ = try awaitSnapshot("Search effect is a reversible edit") { $0.effectCount == before.effectCount }

        try openCommandSearch("magnetica")
        let add = app.buttons["commandSearch.favorite:magnetic"].firstMatch
        XCTAssertTrue(add.waitForExistence(timeout: 5))
        if !add.isSelected { add.tap() }
        app.buttons["commandSearchClose"].firstMatch.tap()
        try openCommandSearch("")
        app.buttons["commandSearch.category.favoritos"].firstMatch.tap()
        XCTAssertTrue(app.buttons["command:magnetic"].waitForExistence(timeout: 5))
        app.buttons["commandSearchClose"].firstMatch.tap()
        XCTAssertEqual(try snapshot().editMode, before.editMode, "Favoriting must not execute the command")
    }

    private func openCommandSearch(_ query: String) throws {
        var open = app.buttons["commandSearchOpen"].firstMatch
        // Redesenho 2026-09-29: com uma seção da camada aberta o topo é só `‹` + título
        // (sem lupa nem engrenagem); o `‹` volta às ferramentas da camada, onde a lupa mora.
        let section = app.otherElements["editor.sectionBar"].firstMatch
        if !open.waitForExistence(timeout: 2), section.exists {
            let back = section.buttons.firstMatch
            XCTAssertTrue(back.isHittable); back.tap()
            open = app.buttons["commandSearchOpen"].firstMatch
        }
        if !open.waitForExistence(timeout: 2) {
            // Omega chrome (área 02): a busca mora no cabeçalho dos Ajustes e no grupo
            // "Mais do AUREA" do Copiar e colar da barra de reprodução (com ou sem camada).
            let clipboard = app.buttons["transport.copyPaste"].firstMatch
            XCTAssertTrue(clipboard.waitForExistence(timeout: 5)); clipboard.tap()
            open = app.buttons["commandSearchOpen"].firstMatch
        }
        XCTAssertTrue(open.waitForExistence(timeout: 5)); XCTAssertTrue(open.isHittable); open.tap()
        let field = app.textFields["commandSearchField"].firstMatch
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        if !query.isEmpty { field.tap(); field.typeText(query) }
    }

    func testSlipChangesContentKeepsBoundsAndUndoRestoresIt() throws {
        let before = try launch("clip-edit")
        try openCommandSearch("slip")
        let command = app.buttons["command:clip_edit"]
        XCTAssertTrue(command.waitForExistence(timeout: 5)); command.tap()
        let advance = app.buttons["clipEdit.forward"]
        XCTAssertTrue(advance.waitForExistence(timeout: 5)); XCTAssertTrue(advance.isEnabled)
        advance.tap()
        let changed = try awaitSnapshot("Slip creates an editable remap in the native layer") {
            ($0.clipTimeRemap.first ?? 0) > 0
        }
        XCTAssertEqual(changed.detail.startFrame, before.detail.startFrame)
        XCTAssertEqual(changed.detail.endFrame, before.detail.endFrame)
        XCTAssertEqual(changed.detail.localPlayhead, before.detail.localPlayhead)
        assertTransform(changed, equals: before)
        try undo()
        _ = try awaitSnapshot("One undo restores the original clip timing") { $0.clipTimeRemap == before.clipTimeRemap && $0.canRedo }
        let roll = app.buttons["clipEdit.mode.4"]
        XCTAssertTrue(roll.exists); roll.tap()
        XCTAssertFalse(advance.isEnabled, "Roll needs an explicit adjacent clip")
    }

    func testText3DLetterControlsPrepareGeometryAndUndoRestoresIt() throws {
        let before = try launch("text-3d")
        XCTAssertFalse(before.textGlyphLayout)
        try openCommandSearch("Text 3D Layout")
        let effect = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "command:effect:")).firstMatch
        XCTAssertTrue(effect.waitForExistence(timeout: 5)); XCTAssertTrue(effect.isEnabled)
        XCTAssertTrue(effect.label.contains("Text 3D Layout")); effect.tap()
        _ = try awaitSnapshot("Letter geometry and effect added together") {
            $0.textGlyphLayout && $0.effectCount == before.effectCount + 1
        }
        XCTAssertTrue(app.staticTexts["Text 3D Layout"].firstMatch.waitForExistence(timeout: 5))
        try undo()
        _ = try awaitSnapshot("Undo restores unsplit geometry and removes the effect") {
            !$0.textGlyphLayout && $0.effectCount == before.effectCount
        }
    }

    func testProceduralPatternsCanBeFoundAddedAndUndone() throws {
        _ = try launch("transform")
        let before = try snapshot()
        for name in ["Stripes", "Radial Rays", "Grid", "Parenting Helper"] {
            try openCommandSearch(name)
            let effect = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "command:effect:")).firstMatch
            XCTAssertTrue(effect.waitForExistence(timeout: 5)); XCTAssertTrue(effect.isEnabled)
            XCTAssertTrue(effect.label.contains(name)); effect.tap()
            _ = try awaitSnapshot("New effect reaches native stack") { $0.effectCount == before.effectCount + 1 }
            try undo()
            _ = try awaitSnapshot("New effect is reversible") { $0.effectCount == before.effectCount }
        }
    }

    func testCinematicMetalMaterialAppliesFromPanelAndCanBeUndone() throws {
        let before = try launch("text-3d")
        try openCommandSearch("material")
        let action = app.buttons["command:environment"]
        XCTAssertTrue(action.waitForExistence(timeout: 5)); action.tap()
        let preset = app.buttons["text3d.materialPreset.6"]
        let scroll = app.scrollViews["text3d.materialScroll"].firstMatch
        XCTAssertTrue(scroll.waitForExistence(timeout: 5))
        for _ in 0..<6 {
            if preset.exists && preset.isHittable { break }
            scroll.swipeUp()
        }
        XCTAssertTrue(preset.isHittable); preset.tap()
        _ = try awaitSnapshot("Cinematic Metal reaches the native material recipe") { $0.textSurfaceFinish == 4 }
        try undo()
        _ = try awaitSnapshot("Undo restores the previous material") { $0.textSurfaceFinish == before.textSurfaceFinish }
    }

    func testVideoTextAndCaptionsPlayForThirtySecondsWithBoundedMemory() throws {
        _ = try launch("playback-stress")
        let play = app.buttons["Repeat on · hold to turn off"].firstMatch
        XCTAssertTrue(play.waitForExistence(timeout: 5))
        play.tap()
        let initial = try awaitSnapshot("Playback actually starts") { $0.playing != 0 }
        var positions: Set<Int64> = []
        var baseline = initial.processFootprintBytes
        for sample in 0..<30 {
            RunLoop.current.run(until: Date().addingTimeInterval(1))
            XCTAssertEqual(app.state, .runningForeground)
            let value = try snapshot()
            XCTAssertNotEqual(value.playing, 0)
            positions.insert(value.corePlayhead)
            if sample == 5 { baseline = value.processFootprintBytes }
            if sample > 5 { XCTAssertLessThan(value.processFootprintBytes, baseline + 180 * 1024 * 1024) }
        }
        XCTAssertGreaterThan(positions.count, 2, "Playhead must advance while decoding video and drawing text/captions")
    }

    func testVideoPreviewKeepsVisiblePixelsAcrossPlaybackPauseAndSeek() throws {
        _ = try launch("playback-stress")
        let play = app.buttons["transport.play"].firstMatch
        XCTAssertTrue(play.waitForExistence(timeout: 5))
        // This fixture starts with repeat enabled. Its label stays the same
        // while playing/paused; a short tap must never toggle the hold action.
        let repeatLabel = play.label
        XCTAssertFalse(repeatLabel.isEmpty)
        play.tap()
        _ = try awaitSnapshot("Video preview starts on the actual native renderer") { $0.playing != 0 }
        XCTAssertEqual(play.label, repeatLabel, "A play tap must preserve repeat")
        var frames: Set<Int64> = []
        var records: [String] = []
        for sample in 0..<8 {
            RunLoop.current.run(until: Date().addingTimeInterval(0.25))
            let state = try snapshot()
            XCTAssertNotEqual(state.playing, 0); frames.insert(state.corePlayhead)
            records.append("frame=\(state.corePlayhead) error=\(state.previewLastError ?? -1) drops=\(state.previewDroppedFrames ?? 0)")
            try assertVisibleVideoPreview("Playing sample \(sample)")
        }
        XCTAssertGreaterThan(frames.count, 2, "The decoder/display must advance rather than retaining one frame forever")
        let pause = app.buttons["transport.play"].firstMatch
        XCTAssertTrue(pause.waitForExistence(timeout: 5)); pause.tap()
        let paused = try awaitSnapshot("Video pauses while keeping the last valid picture") { $0.playing == 0 }
        XCTAssertEqual(play.label, repeatLabel, "A pause tap must preserve repeat")
        try assertVisibleVideoPreview("Paused video frame")
        RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        XCTAssertEqual(try snapshot().corePlayhead, paused.corePlayhead)
        // The actual transport goes to composition start on a long press.
        // A tap navigates keys/markers and need not return to frame zero.
        let start = app.buttons["transport.previous"].firstMatch
        XCTAssertTrue(start.waitForExistence(timeout: 5)); XCTAssertTrue(start.isHittable)
        start.press(forDuration: 0.8)
        _ = try awaitSnapshot("Seek to video start settles") { $0.corePlayhead == 0 }
        try assertVisibleVideoPreview("After backward seek")
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        let from = CGPoint(x: timeline.frame.midX + 70, y: timeline.frame.minY + 14)
        let to = CGPoint(x: from.x - 25, y: from.y)
        coordinate(from).press(forDuration: 0.05, thenDragTo: coordinate(to), withVelocity: .slow, thenHoldForDuration: 0.1)
        _ = try awaitSnapshot("Forward seek remains inside the imported video") {
            $0.playing == 0 && $0.corePlayhead > 0 && $0.corePlayhead < $0.detail.endFrame
        }
        try assertVisibleVideoPreview("After forward seek")
        XCTAssertEqual(play.label, repeatLabel, "Seeking must preserve repeat before resuming")
        XCTAssertTrue(play.waitForExistence(timeout: 5)); play.tap()
        _ = try awaitSnapshot("Play can resume after repeated seeks") { $0.playing != 0 }
        XCTAssertEqual(play.label, repeatLabel, "A resume tap must preserve repeat")
        try assertVisibleVideoPreview("Resumed video frame")
        attach("Native video continuity samples", records.joined(separator: "\n"))
        // A real hold must still toggle repeat, without also issuing play.
        play.tap()
        let heldAt = try awaitSnapshot("Pause before checking the separate hold command") { $0.playing == 0 }
        XCTAssertEqual(play.label, repeatLabel)
        play.press(forDuration: 0.8)
        XCTAssertNotEqual(play.label, repeatLabel, "Holding toggles repeat")
        let afterHold = try snapshot()
        XCTAssertEqual(afterHold.playing, 0, "Holding must not also issue the tap command")
        XCTAssertEqual(afterHold.corePlayhead, heldAt.corePlayhead)
        play.press(forDuration: 0.8)
        XCTAssertEqual(play.label, repeatLabel, "Another hold restores repeat")
        let restoredRepeat = try snapshot()
        XCTAssertEqual(restoredRepeat.playing, 0)
        XCTAssertEqual(restoredRepeat.corePlayhead, heldAt.corePlayhead)
        try assertVisibleVideoPreview("Paused video after independent repeat holds")
    }

    private func assertVisibleVideoPreview(_ label: String) throws {
        try assertVisiblePreviewPixels(label, element: stage)
    }

    private func previewPixelMetrics(_ element: XCUIElement) throws ->
        (screenshot: XCUIScreenshot, bright: Int, dark: Int, green: Int, pixels: Int) {
        let screenshot = element.screenshot()
        let image = try XCTUnwrap(screenshot.image.cgImage)
        let width = 160, height = max(2, Int((160.0 * Double(image.height) / Double(image.width)).rounded()))
        var rgba = [UInt8](repeating: 0, count: width * height * 4)
        let drew = rgba.withUnsafeMutableBytes { bytes -> Bool in
            guard let context = CGContext(data: bytes.baseAddress, width: width, height: height,
                bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                bitmapInfo: CGBitmapInfo.byteOrder32Big.rawValue | CGImageAlphaInfo.premultipliedLast.rawValue) else { return false }
            context.draw(image, in: CGRect(x: 0, y: 0, width: CGFloat(width), height: CGFloat(height))); return true
        }
        guard drew else { throw ProbeError.geometry }
        var bright = 0, dark = 0, green = 0
        for pixel in stride(from: 0, to: rgba.count, by: 4) {
            let r = Int(rgba[pixel]), g = Int(rgba[pixel + 1]), b = Int(rgba[pixel + 2])
            if r > 180 && g > 180 && b > 180 { bright += 1 }
            if r < 64 && g < 64 && b < 64 { dark += 1 }
            if g > 96 && g > r * 3 / 2 + 32 && g > b * 3 / 2 + 32 { green += 1 }
        }
        return (screenshot, bright, dark, green, width * height)
    }

    private func assertVisiblePreviewPixels(_ label: String, element: XCUIElement) throws {
        let measured = try previewPixelMetrics(element)
        let bright = measured.bright, dark = measured.dark, green = measured.green
        // The controlled fixtures have white content on a dark background.
        // A muted placeholder, uniform green or empty picture cannot pass.
        XCTAssertGreaterThan(bright, 5, "\(label): the decoded picture disappeared")
        XCTAssertGreaterThan(dark, 100, "\(label): the fixture background disappeared")
        XCTAssertLessThan(green, measured.pixels / 5, "\(label): preview flashed green")
        let attachment = XCTAttachment(screenshot: measured.screenshot)
        attachment.name = label; attachment.lifetime = .keepAlways; add(attachment)
    }

    func testDockMoveVideoAtTwoSecondsKeepsAppResponsiveAndPreservesDuration() throws {
        let before = try launch("video-move")
        XCTAssertEqual(before.detail.kind, 1)
        XCTAssertEqual(before.corePlayhead, 60)
        XCTAssertEqual(before.detail.startFrame, 0)
        let duration = before.detail.endFrame - before.detail.startFrame
        XCTAssertGreaterThan(duration, 0)
        // Omega painel (área 04): a fileira "ir ao início/fim" saiu (as ações ficam no
        // menu da camada). Dentro do clipe o painel mostra o trio; com o cabeçote
        // fora, o par ◀ Mover · ▶ Esticar ocupa o lugar dele.
        let trim = app.buttons["timeline.cut.start"].firstMatch
        XCTAssertTrue(trim.waitForExistence(timeout: 5)); XCTAssertTrue(trim.isHittable)
        trim.tap()
        let trimmed = try awaitSnapshot("Trim the start at two seconds") { $0.detail.startFrame == 60 }
        let kept = trimmed.detail.endFrame - trimmed.detail.startFrame
        // Omega chrome (área 02, P2-3): sem toque longo — as setas param no começo
        // da composição (e nos marcadores e pontas da camada no caminho).
        for _ in 0..<6 {
            if try snapshot().corePlayhead == 0 { break }
            app.buttons["transport.previous"].firstMatch.tap()
            RunLoop.current.run(until: Date().addingTimeInterval(0.4))
        }
        _ = try awaitSnapshot("Back to the composition start") { $0.corePlayhead == 0 }
        XCTAssertFalse(app.buttons["timeline.cut.split"].firstMatch.exists, "Outside the clip the trio gives way to the pair")
        let move = app.buttons["layer.panel.timeLeft"].firstMatch
        XCTAssertTrue(move.waitForExistence(timeout: 5))
        XCTAssertTrue(move.isHittable)
        move.tap()
        let after = try awaitSnapshot("Video moved to start at the playhead", timeout: 10) {
            $0.detail.startFrame == 0 && $0.corePlayhead == 0
        }
        XCTAssertEqual(after.detail.endFrame - after.detail.startFrame, kept)
        XCTAssertEqual(after.primaryID, before.primaryID)
        XCTAssertEqual(kept, duration - 60)
        try undo()
        try undo()
        let undone = try awaitSnapshot("Undo remains responsive after moving decoded video", timeout: 10) {
            $0.detail.startFrame == before.detail.startFrame && $0.detail.endFrame == before.detail.endFrame
        }
        XCTAssertEqual(undone.corePlayhead, 0)
        XCTAssertEqual(app.state, .runningForeground)
    }

    func testEffectsPanelAddsWithOneTapAndKeepsTheStackAtHand() throws {
        _ = try launch("effects")
        // Omega: o navegador de efeitos (✕ · título · 🔍, Recomendados,
        // Recentes/Favoritos e categorias) abre pelo "+ Adicionar efeito".
        openEffectsBrowserIfNeeded()
        let addTab = app.buttons["effects.close"].firstMatch
        XCTAssertTrue(addTab.waitForExistence(timeout: 5))
        let search = app.buttons["effects.search"].firstMatch
        XCTAssertTrue(search.waitForExistence(timeout: 5)); XCTAssertTrue(search.isHittable)
        XCTAssertGreaterThanOrEqual(search.frame.height, 44)
        let home = app.scrollViews["effects.home"].firstMatch
        let first = app.buttons["effects.category.color_light"].firstMatch
        for _ in 0..<6 where !(first.exists && first.isHittable) && home.exists { home.swipeUp() }
        XCTAssertTrue(first.exists); XCTAssertGreaterThanOrEqual(first.frame.height, 44)
        for _ in 0..<4 { home.swipeUp() }
        app.buttons["effects.plugins"].firstMatch.tap()
        XCTAssertTrue(app.buttons["plugins.install"].firstMatch.waitForExistence(timeout: 5))
        app.buttons["effects.tab.catalog"].firstMatch.tap()
        XCTAssertTrue(home.waitForExistence(timeout: 5))

        // Busca: o campo abre focado acima do teclado; um toque no resultado adiciona.
        search.tap()
        let field = app.textFields["effects.search.field"].firstMatch
        XCTAssertTrue(field.waitForExistence(timeout: 5))
        field.tap(); field.typeText("deep glow")
        let deepGlow = effectCardId("aurea.light.deep_glow")
        let result = app.buttons["effects.result.\(deepGlow)"].firstMatch
        XCTAssertTrue(result.waitForExistence(timeout: 5))
        result.tap()
        let dismissed = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: field)
        XCTAssertEqual(XCTWaiter.wait(for: [dismissed], timeout: 8), .completed)
        _ = try awaitSnapshot("One tap on a search result adds the effect") { $0.effectCount == 1 }

        let leftCatalog = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: addTab)
        XCTAssertEqual(XCTWaiter.wait(for: [leftCatalog], timeout: 5), .completed)
        let row = app.descendants(matching: .any)["effects.expand.\(deepGlow)"].firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        let settings = app.descendants(matching: .any)["effects.settings.\(deepGlow)"].firstMatch
        XCTAssertFalse(settings.exists)
        row.tap()
        XCTAssertTrue(settings.waitForExistence(timeout: 5))
        let header = app.descendants(matching: .any)["effects.settings.header"].firstMatch
        XCTAssertTrue(header.waitForExistence(timeout: 5)); header.tap()

        // O "+ Adicionar efeito" da lista leva de volta ao catálogo, com o recente à vista.
        let stack = app.scrollViews["aurea.effects.stack"].firstMatch
        XCTAssertTrue(stack.waitForExistence(timeout: 5))
        let add = app.buttons["aurea.effects.add"].firstMatch
        for _ in 0..<8 {
            if add.isHittable { break }
            stack.swipeUp()
        }
        XCTAssertTrue(add.isHittable)
        XCTAssertEqual(add.label, "Add effect")
        add.tap()
        XCTAssertTrue(addTab.waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["effects.recent.\(deepGlow)"].firstMatch.waitForExistence(timeout: 5))

        // Ladrilho de categoria abre o grupo; o cartão abre o detalhe e a variação base adiciona.
        let glitch = app.buttons["effects.category.glitch"].firstMatch
        for _ in 0..<6 where !(glitch.exists && glitch.isHittable) && home.exists { home.swipeUp() }
        XCTAssertTrue(glitch.waitForExistence(timeout: 5)); glitch.tap()
        let vhs = app.buttons["effects.card.\(effectCardId("aurea.glitch.vhs"))"].firstMatch
        let grid = app.scrollViews["effects.grid"].firstMatch
        XCTAssertTrue(grid.waitForExistence(timeout: 5))
        for _ in 0..<8 where !(vhs.exists && vhs.isHittable) { grid.swipeUp() }
        XCTAssertTrue(vhs.waitForExistence(timeout: 5))
        vhs.tap()
        _ = try awaitSnapshot("One tap on a grid card adds the effect") { $0.effectCount == 2 }
        // Omega efeitos (P0-2): com um efeito já na camada, o novo entra no FIM da
        // lista, que continua fechada.
        XCTAssertTrue(app.descendants(matching: .any)["effects.expand.\(effectCardId("aurea.glitch.vhs"))"].firstMatch.waitForExistence(timeout: 5))
        XCTAssertFalse(app.descendants(matching: .any)["effects.settings.\(effectCardId("aurea.glitch.vhs"))"].firstMatch.exists)

        try undo()
        _ = try awaitSnapshot("Grid add is one undo step") { $0.effectCount == 1 }
        try undo()
        _ = try awaitSnapshot("Search add is one undo step") { $0.effectCount == 0 }
    }

    func testAdjustmentLayerKeepsTheDockAndAcceptsAnExplicitEffect() throws {
        let before = try launch("null-add")
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        let elements = app.buttons["addBar.Element"].firstMatch
        XCTAssertTrue(elements.waitForExistence(timeout: 5)); elements.tap()
        let adjustment = app.buttons["Adjustment layer"].firstMatch
        XCTAssertTrue(adjustment.waitForExistence(timeout: 5)); adjustment.tap()

        let created = try awaitSnapshot("Adjustment layer is selected after creation") {
            $0.layerCount == before.layerCount + 1 && $0.primaryID != before.primaryID && $0.primaryID > 0
        }
        let addEffect = app.buttons["aurea.effects.add"].firstMatch
        XCTAssertTrue(addEffect.waitForExistence(timeout: 5))
        app.buttons["Back to the layer tools"].firstMatch.tap()
        let closed = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: addEffect)
        XCTAssertEqual(XCTWaiter.wait(for: [closed], timeout: 5), .completed)
        let layer = app.buttons["timeline.layer.\(created.primaryID)"].firstMatch
        XCTAssertTrue(layer.waitForExistence(timeout: 5)); layer.tap()
        _ = try awaitSnapshot("Selecting an adjustment layer returns to its dock") {
            $0.primaryID == created.primaryID && $0.sheet == "dock"
        }
        XCTAssertFalse(addEffect.exists)
        let effects = app.buttons["layer.panel.effects"].firstMatch
        XCTAssertTrue(effects.waitForExistence(timeout: 5)); effects.tap()
        XCTAssertTrue(addEffect.waitForExistence(timeout: 5)); addEffect.tap()

        let search = app.buttons["effects.search"].firstMatch
        XCTAssertTrue(search.waitForExistence(timeout: 5)); search.tap()
        let field = app.textFields["effects.search.field"].firstMatch
        XCTAssertTrue(field.waitForExistence(timeout: 5)); field.tap(); field.typeText("directional blur")
        let type = effectCardId("aurea.blur.directional")
        let result = app.buttons["effects.result.\(type)"].firstMatch
        XCTAssertTrue(result.waitForExistence(timeout: 5)); result.tap()
        _ = try awaitSnapshot("Visual effect is added to the adjustment layer") {
            $0.primaryID == created.primaryID && $0.effectCount == 1
        }
        XCTAssertTrue(app.descendants(matching: .any)["effects.expand.\(type)"].firstMatch.waitForExistence(timeout: 5))
    }

    func testAdjustmentLayerMovesSelectedEffectKeysWithoutMovingTheClip() throws {
        let before = try launch("timeline-adjustment-keys")
        XCTAssertEqual(before.sheet, "dock")
        XCTAssertEqual(before.curveKeys.filter { $0.property == 31 }.map(\.time).sorted(), [10, 30])
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        let ppf: CGFloat = 100 / 30
        func point(_ frame: Int64) throws -> XCUICoordinate {
            let bounds = timeline.frame
            let playhead = try snapshot().playhead
            return coordinate(CGPoint(x: bounds.midX + CGFloat(frame - playhead) * ppf, y: bounds.minY + 58))
        }

        // A plain tap on the clip body leaves FX closed.
        try point(63).tap()
        _ = try awaitSnapshot("Adjustment layer body leaves its dock open") { $0.sheet == "dock" && $0.primaryID == before.primaryID }

        // The two local times come from different closed effects on a clip starting at 15.
        let singleStart = try point(25), singleEnd = try point(33)
        singleStart.press(forDuration: 0.05, thenDragTo: singleEnd, withVelocity: .slow, thenHoldForDuration: 0.1)
        let single = try awaitSnapshot("A single closed-effect diamond is picked without opening a curve") {
            $0.keySelectionCount == 1 && $0.sheet == "dock"
        }
        XCTAssertEqual(single.curveKeys, before.curveKeys)
        XCTAssertEqual(single.layerStarts, before.layerStarts)
        let select = app.buttons["timeline.keys.select"].firstMatch
        XCTAssertTrue(select.waitForExistence(timeout: 5)); select.tap()
        _ = try awaitSnapshot("Adjustment keyframe select mode") { $0.keySelectMode == true }
        try point(45).tap()
        _ = try awaitSnapshot("The second effect key joins the batch") { $0.keySelectionCount == 2 }

        let start = try point(25), end = try point(37)
        start.press(forDuration: 0.05, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("The selected effect keys move together") {
            let times = $0.curveKeys.filter { $0.property == 31 }.map(\.time).sorted()
            return times.count == 2 && times[0] > 10 && times[1] - times[0] == 20
        }
        XCTAssertEqual(moved.layerStarts, before.layerStarts)
        XCTAssertEqual(moved.layerEnds, before.layerEnds)
        XCTAssertEqual(moved.effectCount, 2)
        XCTAssertEqual(moved.keySelectionCount, 2)
        try undo()
        _ = try awaitSnapshot("One undo restores the adjustment effect keys") {
            $0.curveKeys == before.curveKeys && $0.layerStarts == before.layerStarts
        }
    }

    /// O id do cartão (`effects.card.<id>`): FNV-1a 32 da chave, sem sinal — o
    /// mesmo `typeId` do motor (o teste não liga no app, então refaz a conta).
    private func effectCardId(_ key: String) -> String {
        var h: UInt32 = 0x811C_9DC5
        for byte in key.utf8 { h ^= UInt32(byte); h = h &* 16_777_619 }
        return String(h)
    }

    /// Omega efeitos: camada vazia não abre mais o navegador sozinha; o
    /// "+ Adicionar efeito" do painel (`aurea.effects.add`) abre.
    private func openEffectsBrowserIfNeeded() {
        let close = app.buttons["effects.close"].firstMatch
        if close.waitForExistence(timeout: 2) { return }
        let add = app.buttons["aurea.effects.add"].firstMatch
        if add.waitForExistence(timeout: 5) { add.tap() }
        _ = close.waitForExistence(timeout: 5)
    }

    func testFloatingAddRestoresPreviewAndClosesAfterSelection() throws {
        let before = try launch("layer-dock")
        let frame = stage.frame
        // O "+" saiu: sem camada escolhida, a barra fixa de adicionar fica embaixo.
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        let category = app.buttons["addBar.Shape"].firstMatch
        XCTAssertTrue(category.waitForExistence(timeout: 5))
        XCTAssertGreaterThanOrEqual(stage.frame.height, frame.height - 1)
        let bubbles = XCTAttachment(screenshot: app.screenshot())
        bubbles.name = "Add bar categories"; bubbles.lifetime = .keepAlways; self.add(bubbles)
        category.tap()
        let circle = app.buttons["Circle"].firstMatch
        XCTAssertTrue(circle.waitForExistence(timeout: 5))
        let dialog = XCTAttachment(screenshot: app.screenshot())
        dialog.name = "Embedded shape page"; dialog.lifetime = .keepAlways; self.add(dialog)
        circle.tap()
        _ = try awaitSnapshot("Shape added and editor responds") { $0.layerCount == before.layerCount + 1 }
        XCTAssertFalse(category.exists)
        XCTAssertFalse(circle.exists)
        XCTAssertEqual(stage.frame.height, frame.height, accuracy: 1)
        try undo()
        // Undo deletes the selected new layer, so the probe intentionally has
        // no geometry. Decode the layer summary instead of requiring Detail.
        struct LayerSummary: Decodable {
            let layerCount: Int
            let selectionCount: Int
            let canRedo: Bool
        }
        let restored = XCTNSPredicateExpectation(predicate: NSPredicate { element, _ in
            guard let view = element as? XCUIElement,
                  let json = view.value as? String, let data = json.data(using: .utf8),
                  let value = try? JSONDecoder().decode(LayerSummary.self, from: data) else { return false }
            return value.layerCount == before.layerCount && value.selectionCount == 0 && value.canRedo
        }, object: stage)
        XCTAssertEqual(XCTWaiter.wait(for: [restored], timeout: 6), .completed)
        attach("After undo added shape", stage.value as? String ?? "missing")
    }

    private func scrollToAddCategory(_ name: String) -> XCUIElement {
        let bar = app.scrollViews["addBar.scroll"].firstMatch
        XCTAssertTrue(bar.waitForExistence(timeout: 5))
        let button = app.buttons["addBar.\(name)"].firstMatch
        for _ in 0..<5 {
            if button.isHittable { break }
            bar.swipeLeft()
        }
        XCTAssertTrue(button.isHittable, "Missing add category \(name)")
        return button
    }

    func testScrollableAddBarOpensDirectCategories() throws {
        _ = try launch("layer-dock")
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        XCTAssertFalse(app.buttons["addBar.more"].firstMatch.exists)
        for name in ["Shape", "Media", "Audio", "Text", "Element", "Model3D", "Camera3D", "Null", "Captions"] {
            XCTAssertTrue(scrollToAddCategory(name).isHittable)
        }
        app.scrollViews["addBar.scroll"].firstMatch.swipeRight()
        scrollToAddCategory("Model3D").tap()
        XCTAssertTrue(app.buttons["add.model3d.shapes"].firstMatch.waitForExistence(timeout: 5))
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "Direct 3D gallery"; shot.lifetime = .keepAlways; self.add(shot)
        app.buttons["add.close"].firstMatch.tap()
        app.scrollViews["addBar.scroll"].firstMatch.swipeRight()
        scrollToAddCategory("Element").tap()
        app.buttons["add.element.vector"].firstMatch.tap()
        XCTAssertTrue(app.buttons["add.vector.rect"].firstMatch.waitForExistence(timeout: 5))
    }

    func testTextPresetFromTheAddBarAddsOneAnimatedText() throws {
        let before = try launch("layer-dock")
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        scrollToAddCategory("Element").tap()
        app.buttons["add.element.textPresets"].firstMatch.tap()
        let card = app.buttons.matching(NSPredicate(format: "label BEGINSWITH %@", "Add text with")).firstMatch
        XCTAssertTrue(card.waitForExistence(timeout: 5)); card.tap()
        _ = try awaitSnapshot("Text preset adds one layer") { $0.layerCount == before.layerCount + 1 }
        XCTAssertFalse(card.exists)
    }

    func testShortTapDoesNotMoveScaleOrRotateLayer() throws {
        let before = try launch("transform")
        coordinate(bodyCenter(before)).tap()
        // Observe a full probe refresh window, not an immediate stale value.
        let deadline = Date().addingTimeInterval(0.6)
        repeat {
            let after = try snapshot()
            assertTransform(after, equals: before)
            XCTAssertEqual(after.primaryID, before.primaryID)
            RunLoop.current.run(until: Date().addingTimeInterval(0.05))
        } while Date() < deadline
    }

    func testBodyDragChangesPositionAndOneUndoRestoresIt() throws {
        let before = try launch("transform")
        let start = bodyCenter(before)
        let end = CGPoint(x: start.x + 54, y: start.y + 28)
        try requireInsideStage(start, end)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("Drag changes core position") {
            !$0.isManipulating && self.distance($0.detail.position, before.detail.position) > 1
        }
        XCTAssertEqual(moved.primaryID, before.primaryID)
        assertVector(moved.detail.scale, equals: before.detail.scale)
        assertVector(moved.detail.rotation, equals: before.detail.rotation)
        try undo()
        let restored = try awaitSnapshot("One undo restores the drag") { self.sameTransform($0, before) && $0.canRedo }
        assertTransform(restored, equals: before)
    }

    func testPinchChangesScaleWithoutTranslationAndOneUndoRestoresIt() throws {
        let before = try launch("transform")
        // XCUIElement.pinch centers its two touches on the actual preview.
        // The core-created transform fixture must cover that midpoint.
        let center = bodyCenter(before)
        XCTAssertLessThan(hypot(center.x - stage.frame.midX, center.y - stage.frame.midY), 12)
        stage.pinch(withScale: 1.35, velocity: 0.6)
        let scaled = try awaitSnapshot("Pinch changes core scale") {
            !$0.isManipulating && abs($0.detail.scale[0] - before.detail.scale[0]) > 0.02
        }
        assertVector(scaled.detail.position, equals: before.detail.position)
        XCTAssertGreaterThan(scaled.detail.scale[0], before.detail.scale[0])
        XCTAssertEqual(scaled.detail.scale[0] / before.detail.scale[0],
                       scaled.detail.scale[1] / before.detail.scale[1], accuracy: 0.005)
        // XCTest synthesizes scale on a best-effort basis; do not require 1.35 exactly.
        try undo()
        _ = try awaitSnapshot("One undo restores scale and rotation") { self.sameTransform($0, before) && $0.canRedo }
    }

    func testShapeRightHandleChangesWidthAndOneUndoRestoresGeometry() throws {
        let before = try launch("shape-edit")
        XCTAssertGreaterThanOrEqual(before.shapeParams.count, 7)
        let c = before.detail.corners
        // ShapeEditStage.kt handle 5: midpoint of TR/BR, in composition pixels.
        let start = screenPoint(x: (c[2] + c[4]) / 2, y: (c[3] + c[5]) / 2, snapshot: before)
        let end = CGPoint(x: start.x + 36, y: start.y)
        try requireInsideStage(start, end)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        let changed = try awaitSnapshot("Shape handle changes source width") {
            $0.shapeParams.count >= 7 && $0.shapeParams[5] > before.shapeParams[5] + 1
        }
        // This must resize the core silhouette, not merely scale its transform.
        assertVector(changed.detail.scale, equals: before.detail.scale)
        assertVector(changed.detail.position, equals: before.detail.position)
        XCTAssertGreaterThan(changed.detail.sourceSize[0], before.detail.sourceSize[0])
        try undo()
        let restored = try awaitSnapshot("One undo restores shape parameters") {
            $0.canRedo && self.sameVector($0.shapeParams, before.shapeParams)
        }
        assertVector(restored.detail.sourceSize, equals: before.detail.sourceSize)
        assertTransform(restored, equals: before)
    }

    func testMediaLabEffectsReachNativeRendererAndUndo() throws {
        _ = try launch("transform")
        let before = try snapshot()
        for name in ["JPEG Glitch", "Signal Analog", "Tracery", "Deep Glow 2", "Shadow Studio 3"] {
            try openCommandSearch(name)
            let effect = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "command:effect:")).firstMatch
            XCTAssertTrue(effect.waitForExistence(timeout: 5)); XCTAssertTrue(effect.isEnabled)
            XCTAssertTrue(effect.label.contains(name)); effect.tap()
            _ = try awaitSnapshot("Media Lab effect reaches the native stack") { $0.effectCount == before.effectCount + 1 }
            RunLoop.current.run(until: Date().addingTimeInterval(0.5))
            XCTAssertEqual(app.state, .runningForeground)
            let screenshot = XCTAttachment(screenshot: app.screenshot())
            screenshot.name = name; screenshot.lifetime = .keepAlways; add(screenshot)
            try undo()
            _ = try awaitSnapshot("Media Lab effect can be undone") { $0.effectCount == before.effectCount }
        }
    }

    func testCurvesOpenForNullYAndShapeHeightInCompactPanel() throws {
        for scene in ["curve-null", "curve-shape"] {
            let prepared = try launch(scene)
            if scene == "curve-null" {
                XCTAssertNotEqual(prepared.detail.animatedMask & 2, 0,
                                  "The fixture must insert real Y keyframes before testing curve access")
            }
            let open = app.buttons["Edit the property curve"].firstMatch
            XCTAssertTrue(open.waitForExistence(timeout: 5)); XCTAssertTrue(open.isEnabled)
            open.tap()
            let state = try awaitSnapshot("Animated component opens its curve") { $0.sheet == "curve" }
            XCTAssertEqual(state.curveProperty, scene == "curve-null" ? 1 : 35)
            XCTAssertEqual(state.curveParam, scene == "curve-null" ? 0 : 6)
            let panel = app.otherElements["curve.panel"].firstMatch
            XCTAssertTrue(panel.waitForExistence(timeout: 5))
            XCTAssertLessThanOrEqual(panel.frame.height, 281)
            let play = app.buttons["transport.play"].firstMatch
            XCTAssertTrue(play.exists && play.isHittable)
            XCTAssertFalse(panel.frame.intersects(play.frame), "The curve panel must leave the playback control clear")
            let playPoint = coordinate(CGPoint(x: play.frame.midX, y: play.frame.midY))
            playPoint.tap()
            _ = try awaitSnapshot("Preview can play with the curve panel open") { $0.playing != 0 }
            playPoint.tap()
            _ = try awaitSnapshot("Preview can pause with the curve panel open") { $0.playing == 0 }
            for mode in [1, 2, 0] {
                // Omega painel (P1-11): os modos do gráfico moram no ⋯ do editor de curva.
                openCurveMenu()
                let button = app.buttons["curve.mode.\(mode)"].firstMatch
                XCTAssertTrue(button.waitForExistence(timeout: 5)); button.tap()
                XCTAssertEqual(app.state, .runningForeground)
            }
            let screenshot = XCTAttachment(screenshot: app.screenshot())
            screenshot.name = "Compact themed graph \(scene)"; screenshot.lifetime = .keepAlways; add(screenshot)
            app.terminate()
        }
    }

    func testTimelineDragChangesRealCorePlayheadAndKeepsLayerTransform() throws {
        let before = try launch("transform")
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        XCTAssertTrue(timeline.isHittable)
        // Drag the ruler left. No direct seek/scrub engine calls in this test.
        let start = CGPoint(x: timeline.frame.midX + 70, y: timeline.frame.minY + 14)
        let end = CGPoint(x: start.x - 90, y: start.y)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("Timeline drag reaches a nonzero frame in the real C++ clock") {
            $0.corePlayhead > before.corePlayhead + 5 && $0.playhead == $0.corePlayhead
        }
        assertTransform(moved, equals: before)
        XCTAssertEqual(moved.primaryID, before.primaryID)
        // An optimistic UI value must not snap back to zero on the next core poll.
        let deadline = Date().addingTimeInterval(0.8)
        repeat {
            let current = try snapshot()
            XCTAssertEqual(current.corePlayhead, moved.corePlayhead)
            XCTAssertEqual(current.playhead, current.corePlayhead)
            RunLoop.current.run(until: Date().addingTimeInterval(0.05))
        } while Date() < deadline
    }

    func testTimelineSeekRefreshesThePublishedAnimatedLayerDetail() throws {
        let before = try launch("curve-null")
        XCTAssertEqual(before.detail.position[1], 200, accuracy: 0.01)
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5)); XCTAssertTrue(timeline.isHittable)
        let start = CGPoint(x: timeline.frame.midX + 70, y: timeline.frame.minY + 14)
        let end = CGPoint(x: start.x - 90, y: start.y)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("The inspector follows the native seek, even after an optimistic UI update") {
            guard let shown = $0.publishedDetail, shown.position.count == 3 else { return false }
            return $0.corePlayhead > 5 && $0.playhead == $0.corePlayhead
                && shown.localPlayhead == $0.detail.localPlayhead
                && abs(shown.position[1] - $0.detail.position[1]) < 0.01
                && shown.position[1] > before.detail.position[1] + 1
        }
        XCTAssertEqual(moved.publishedDetail?.localPlayhead, moved.corePlayhead)
    }

    func testHorizontalSwipeOnClipOnlyScrolls() throws {
        _ = try launch("layer-dock")
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        let cleared = try awaitSnapshot("Selection cleared") { $0.selectionCount == 0 }
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        // Meio da 1ª barra: fileiras a partir de 44 (riscos 14 + relógio 30), pílula 48..76, barra 50..76.
        let start = CGPoint(x: timeline.frame.midX + 40, y: timeline.frame.minY + 62)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(CGPoint(x: start.x - 60, y: start.y)), withVelocity: .slow, thenHoldForDuration: 0.1)
        RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        let after = try snapshot()
        XCTAssertEqual(after.selectionCount, 0)
        XCTAssertEqual(after.layerStarts, cleared.layerStarts)
    }

    /// Camada escolhida com a doca aberta: a timeline é a fileira única dela,
    /// "sem ficar impossível de mexer" (par do Timeline.kt/EditorScreen.kt).
    /// Arrastar na barra compacta só rola (nunca desmarca) e o ícone do tipo na
    /// calha ABRE as trilhas da camada em vez de sair.
    func testCompactDockRowScrollsWithoutDeselectingAndGutterOpensTracks() throws {
        let before = try launch("layer-dock")
        _ = try awaitSnapshot("The layer opens with its dock") { $0.sheet == "dock" && $0.selectionCount == 1 }
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        let frame = timeline.frame
        // A barra compacta (fileiras a partir de 44; barra em 50..76), longe das alças e das setas.
        let start = CGPoint(x: frame.midX + 60, y: frame.minY + 62)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(CGPoint(x: start.x - 60, y: start.y)),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        RunLoop.current.run(until: Date().addingTimeInterval(0.6))
        let swiped = try snapshot()
        XCTAssertEqual(swiped.selectionCount, 1, "A horizontal drag on the compact row must never deselect")
        XCTAssertEqual(swiped.sheet, "dock")
        XCTAssertEqual(swiped.primaryID, before.primaryID)
        XCTAssertEqual(swiped.layerStarts, before.layerStarts, "A plain drag only scrolls; it does not move the clip")
        // O quadradinho do tipo na pílula (x 32..54; o olho é x < 28): abre as trilhas, não sai.
        coordinate(CGPoint(x: frame.minX + 43, y: frame.minY + 62)).tap()
        let deadline = Date().addingTimeInterval(0.8)
        repeat {
            let state = try snapshot()
            XCTAssertEqual(state.selectionCount, 1, "The gutter icon opens the tracks instead of leaving the layer")
            XCTAssertEqual(state.sheet, "dock")
            RunLoop.current.run(until: Date().addingTimeInterval(0.05))
        } while Date() < deadline
    }

    /// Omega painel (área 04): a grade fixa do painel da camada (sem rolagem): os
    /// botões da forma ficam na mesma fileira, com alvo de 44+, e abrem o painel.
    func testLayerPanelGridOpensTheSelectedTool() throws {
        let before = try launch("layer-dock")
        let panel = app.otherElements["layer.panel"].firstMatch
        XCTAssertTrue(panel.waitForExistence(timeout: 5))
        let edit = app.buttons["layer.panel.edit"].firstMatch
        XCTAssertTrue(edit.isHittable)
        XCTAssertGreaterThanOrEqual(edit.frame.height, 44)
        let stageBefore = stage.frame
        let move = app.buttons["layer.panel.moveTransform"].firstMatch
        XCTAssertTrue(move.isHittable)
        XCTAssertEqual(move.frame.midY, edit.frame.midY, accuracy: 1)
        let color = app.buttons["layer.panel.colorFill"].firstMatch
        XCTAssertTrue(color.isHittable)
        XCTAssertGreaterThanOrEqual(color.frame.height, 44)
        XCTAssertTrue(app.buttons["layer.panel.blendOpacity"].firstMatch.isHittable)
        XCTAssertEqual(stage.frame.height, stageBefore.height, accuracy: 1)
        XCTAssertEqual(try snapshot().primaryID, before.primaryID)
        color.tap()
        _ = try awaitSnapshot("The grid opens the chosen layer panel") {
            $0.sheet == "panel" && $0.primaryID == before.primaryID
        }
        XCTAssertTrue(app.staticTexts["Fill"].firstMatch.waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["Outline colour"].firstMatch.exists)
    }

    func testDeleteLayerButtonIsVisibleAndUndoRestoresTheLayer() throws {
        let before = try launch("layer-dock")
        let delete = app.buttons["layer.delete"].firstMatch
        XCTAssertTrue(delete.waitForExistence(timeout: 5))
        XCTAssertTrue(delete.isHittable)
        XCTAssertGreaterThanOrEqual(delete.frame.width, 44)
        XCTAssertGreaterThanOrEqual(delete.frame.height, 44)
        XCUIDevice.shared.orientation = .landscapeLeft
        RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        XCTAssertTrue(delete.isHittable, "Delete stays reachable in landscape")
        XCUIDevice.shared.orientation = .portrait
        RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        XCTAssertTrue(delete.isHittable)
        delete.tap()
        _ = try awaitSnapshot("Delete removes the selected layer") { $0.layerCount == before.layerCount - 1 }
        try undo()
        _ = try awaitSnapshot("Undo restores the removed layer") { $0.layerCount == before.layerCount }
    }

    func testHoldingLayerToMoveDoesNotOpenOptionsButTapDoes() throws {
        _ = try launch("layer-dock")
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        let frame = timeline.frame
        // First row, inside the clip body (bar at 50..76), away from its trim handles.
        let start = CGPoint(x: frame.midX + 40, y: frame.minY + 62)
        let end = CGPoint(x: start.x + 45, y: start.y)
        coordinate(start).press(forDuration: 0.7, thenDragTo: coordinate(end),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("Long press moves the unselected layer without opening its options") {
            $0.detail.startFrame > 0 && $0.sheet == "addBar"
        }
        XCTAssertEqual(timeline.frame.height, frame.height, accuracy: 1)
        XCTAssertEqual(moved.selectionCount, 1)
        coordinate(end).tap()
        _ = try awaitSnapshot("A deliberate tap opens the layer options") { $0.sheet == "dock" }
    }

    func testRotationRulerKeysXYZTogether() throws {
        let before = try launch("rotation-isolation")
        let mode = app.descendants(matching: .any)["aurea.panel.mode.2"].firstMatch
        XCTAssertTrue(mode.waitForExistence(timeout: 5)); mode.tap()
        let axis = app.buttons["transform.rotation.vector.axis.0"]
        XCTAssertTrue(axis.waitForExistence(timeout: 5)); axis.tap()
        let ruler = app.descendants(matching: .any)["transform.rotation.vector.ruler"].firstMatch
        XCTAssertTrue(ruler.waitForExistence(timeout: 5))
        let frame = ruler.frame
        let start = CGPoint(x: frame.midX - frame.width * 0.2, y: frame.midY)
        let end = CGPoint(x: frame.midX + frame.width * 0.2, y: frame.midY)
        app.buttons["stage.autokey"].tap()
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end), withVelocity: .slow, thenHoldForDuration: 0.1)
        let layout = try awaitSnapshot("Auto-Key off moves existing animation without inserting keys") {
            $0.curveKeys.contains { $0.property == 6 && $0.time == 0 && abs($0.value) > 1 }
        }
        XCTAssertEqual(layout.curveKeys.count, before.curveKeys.count)
        try undo()
        _ = try awaitSnapshot("Layout adjustment undoes once") { $0.curveKeys == before.curveKeys }
        app.buttons["stage.autokey"].tap()
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end), withVelocity: .slow, thenHoldForDuration: 0.1)
        let changed = try awaitSnapshot("Rotation XYZ receives one grouped key at the playhead") {
            $0.curveKeys.contains { $0.property == 6 && $0.time == 15 && abs($0.value) > 1 }
        }
        XCTAssertEqual(changed.curveKeys.count, before.curveKeys.count + 3)
        XCTAssertEqual(changed.curveKeys.filter { $0.time != 15 }, before.curveKeys)
        for property in [7, 8] {
            XCTAssertEqual(changed.curveKeys.first { $0.property == property && $0.time == 15 }?.value,
                           before.curveKeys.first { $0.property == property }?.value)
        }
        try undo()
        _ = try awaitSnapshot("Undo restores all three rotation tracks") { $0.curveKeys == before.curveKeys }
    }

    /// Os componentes que o gráfico edita juntos. Camada/nulo/câmera 3D: o grupo
    /// XYZ da propriedade (posição, escala, rotação, pivô) — decisão do build 2125
    /// ("Keyframes XYZ agrupados… o gráfico sincroniza curvas e arrastos do grupo
    /// XYZ", `graphKeyGroup` no iOS e no EditorStore.kt). Nulo 2D: no GRÁFICO, só o componente
    /// escolhido (Posição X e Y são trilhas independentes).
    /// `linked`: curva aplicada à PROPRIEDADE pelo painel/preset — o motor leva a
    /// mesma curva a todos os eixos com keyframe no instante, também no 2D (beta
    /// "o Y não acompanha o X", `linked_axis_refs` em Command.hpp); a cena 2D só
    /// tem X e Y.
    private func curveGroup(_ property: Int, threeD: Bool, linked: Bool = false) -> Set<Int> {
        guard threeD || linked, property < 12 else { return [property] }
        let base = property / 3 * 3
        return threeD ? [base, base + 1, base + 2] : [base, base + 1]
    }
    /// "curve-isolation": nulo 3D com X/Y/Z em 0/30/60; "curve-isolation-2d": nulo 2D com X/Y.
    private let curveScenes: [(scene: String, threeD: Bool)] = [("curve-isolation", true), ("curve-isolation-2d", false)]

    func testCurvePresetEasesEveryAxisOfOnlyTheSelectedSegment() throws {
        for (scene, threeD) in curveScenes {
            let before = try launch(scene)
            let open = app.buttons["Edit the property curve"].firstMatch
            XCTAssertTrue(open.waitForExistence(timeout: 5)); open.tap()
            let selected = try awaitSnapshot("Property curve opens") { $0.sheet == "curve" }
            let group: Set<Int> = curveGroup(Int(selected.curveProperty), threeD: threeD, linked: true)
            XCTAssertEqual(group.count, threeD ? 3 : 2)
            let preset = app.buttons["curve.category.bounces"].firstMatch
            XCTAssertTrue(preset.waitForExistence(timeout: 5)); XCTAssertTrue(preset.isHittable); preset.tap()
            // 1.1.5: os parâmetros moram na folha (o arrasto no gráfico deixa a curva livre).
            let params = app.buttons["curve.params"].firstMatch
            XCTAssertTrue(params.waitForExistence(timeout: 5)); params.tap()
            let count = app.buttons["curve.bounce.count"].firstMatch
            XCTAssertTrue(count.waitForExistence(timeout: 5)); count.tap()
            XCTAssertTrue(count.label.contains("4"))
            let strength = app.sliders["curve.bounce.strength"].firstMatch
            XCTAssertTrue(strength.waitForExistence(timeout: 5))
            strength.adjust(toNormalizedSliderPosition: 0.75)
            // O segmento que SAI do keyframe 0 em TODOS os eixos (X e Y no 2D, XYZ no 3D).
            let changed = try awaitSnapshot("Preset changes the selected outgoing segment (\(scene))") { state in
                group.allSatisfy { property in
                    state.curveKeys.contains { $0.property == property && $0.time == 0 && $0.interpolation == 7 }
                }
            }
            let close = app.buttons["curve.params.close"].firstMatch
            if close.waitForExistence(timeout: 2) { close.tap() }
            // Nenhum outro segmento, componente fora do grupo, tempo ou valor muda.
            let untouched: (CurveKey) -> Bool = { !group.contains($0.property) || $0.time != 0 }
            XCTAssertEqual(before.curveKeys.filter(untouched), changed.curveKeys.filter(untouched))
            XCTAssertEqual(before.curveKeys.map(\.time), changed.curveKeys.map(\.time))
            XCTAssertEqual(before.curveKeys.map(\.value), changed.curveKeys.map(\.value))
            // Preset, saltos e amplitude são passos próprios (igual ao Android):
            // cada desfazer volta um, nunca metade do grupo XYZ, e o último
            // devolve TODAS as curvas originais.
            for _ in 0..<5 {
                if (try? snapshot())?.curveKeys == before.curveKeys { break }
                try undo()
                RunLoop.current.run(until: Date().addingTimeInterval(0.5))
                let state = try snapshot()
                let bouncing = group.filter { property in
                    state.curveKeys.contains { $0.property == property && $0.time == 0 && $0.interpolation == 7 }
                }
                XCTAssertTrue(bouncing.isEmpty || bouncing.count == group.count, "Undo never splits the XYZ easing (\(scene))")
            }
            _ = try awaitSnapshot("Undo restores all original curves (\(scene))") { $0.curveKeys == before.curveKeys }
            app.terminate()
        }
    }

    func testValueGraphDragsTimeAndValueWithoutChangingOtherTracks() throws {
        for (scene, threeD) in curveScenes {
            let before = try launch(scene)
            app.buttons["Edit the property curve"].firstMatch.tap()
            let selected = try awaitSnapshot("Graph opens") { $0.sheet == "curve" }
            let property = Int(selected.curveProperty)
            let group: Set<Int> = curveGroup(property, threeD: threeD)
            openCurveMenu(); app.buttons["curve.mode.1"].firstMatch.tap()
            let graph = app.otherElements["curve.trackGraph"].firstMatch
            XCTAssertTrue(graph.waitForExistence(timeout: 5))
            let frame = graph.frame
            let start = CGPoint(x: frame.midX, y: frame.midY)
            let end = CGPoint(x: start.x + 20, y: start.y - 15)
            coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end), withVelocity: .slow, thenHoldForDuration: 0.1)
            let moved = try awaitSnapshot("Value graph changes both frame and value (\(scene))") {
                $0.curveKeys.contains { $0.property == property && $0.time > 30 && $0.time < 60 && $0.value > 230 }
            }
            let other: (CurveKey) -> Bool = { !group.contains($0.property) }
            XCTAssertEqual(before.curveKeys.filter(other), moved.curveKeys.filter(other))
            XCTAssertEqual(moved.curveKeys.count, before.curveKeys.count)
            let target: Int = moved.curveKeys.first { $0.property == property && $0.time > 30 && $0.time < 60 }?.time ?? -1
            for peer in group {
                // O grupo anda junto no tempo; só o componente arrastado muda de valor.
                if peer != property {
                    XCTAssertTrue(moved.curveKeys.contains { $0.property == peer && $0.time == target && $0.value == 230 },
                                  "XYZ peer \(peer) follows the dragged key in time and keeps its value")
                }
                // Os keyframes 0 e 60 do grupo ficam onde estavam.
                XCTAssertEqual(moved.curveKeys.filter { $0.property == peer && $0.time != target },
                               before.curveKeys.filter { $0.property == peer && $0.time != 30 })
            }
            try undo()
            _ = try awaitSnapshot("One undo restores time and value (\(scene))") { $0.curveKeys == before.curveKeys }
            app.terminate()
        }
    }

    func testSpeedGraphHandleEditsOnlyOutgoingIntervalAndUndoesOnce() throws {
        for (scene, threeD) in curveScenes {
            let before = try launch(scene)
            app.buttons["Edit the property curve"].firstMatch.tap()
            let selected = try awaitSnapshot("Graph opens") { $0.sheet == "curve" }
            let group: Set<Int> = curveGroup(Int(selected.curveProperty), threeD: threeD)
            openCurveMenu(); app.buttons["curve.mode.2"].firstMatch.tap()
            let graph = app.otherElements["curve.trackGraph"].firstMatch
            XCTAssertTrue(graph.waitForExistence(timeout:5))
            let frame = graph.frame
            let start = CGPoint(x:frame.minX+frame.width*0.2024,y:frame.minY+frame.height*0.0968)
            let end = CGPoint(x:start.x+12,y:frame.minY+frame.height*0.4)
            coordinate(start).press(forDuration:0.05,thenDragTo:coordinate(end),withVelocity:.slow,thenHoldForDuration:0.1)
            let changed = try awaitSnapshot("Speed handle changes the selected interval (\(scene))") {
                $0.curveKeys != before.curveKeys
            }
            let untouched: (CurveKey) -> Bool = { !group.contains($0.property) || $0.time != 0 }
            XCTAssertEqual(before.curveKeys.filter(untouched),changed.curveKeys.filter(untouched))
            XCTAssertEqual(before.curveKeys.map(\.time),changed.curveKeys.map(\.time))
            XCTAssertEqual(before.curveKeys.map(\.value),changed.curveKeys.map(\.value))
            // O intervalo que sai do keyframe 0 ganha a curva de velocidade no grupo inteiro.
            let outgoing: [CurveKey] = changed.curveKeys.filter { group.contains($0.property) && $0.time == 0 }
            XCTAssertEqual(outgoing.count, group.count)
            XCTAssertTrue(outgoing.allSatisfy { $0.interpolation == 2 }, "Speed handle writes a Bezier segment on every grouped axis")
            try undo()
            _ = try awaitSnapshot("Undo restores speed curve (\(scene))") { $0.curveKeys == before.curveKeys }
            app.terminate()
        }
    }

    func testGraphMovesSelectedKeysTogetherAndUndoesOnce() throws {
        let before = try launch("curve-isolation")
        app.buttons["Edit the property curve"].firstMatch.tap()
        let selected = try awaitSnapshot("Graph opens") { $0.sheet == "curve" }
        openCurveMenu(); app.buttons["curve.mode.1"].firstMatch.tap()
        app.buttons["curve.multi"].tap()
        app.buttons["All"].tap()
        let graph = app.otherElements["curve.trackGraph"].firstMatch
        XCTAssertTrue(graph.waitForExistence(timeout: 5))
        let frame = graph.frame
        let start = CGPoint(x: frame.midX, y: frame.midY)
        coordinate(start).press(forDuration: 0.05,
            thenDragTo: coordinate(CGPoint(x: start.x + 20, y: start.y)), withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("All selected keys move in the same gesture") {
            ($0.curveKeys.filter { $0.property == Int(selected.curveProperty) }.map(\.time).min() ?? 0) > 0
        }
        let times = moved.curveKeys.filter { $0.property == Int(selected.curveProperty) }.map(\.time).sorted()
        XCTAssertEqual(times.count, 3)
        if times.count == 3 { XCTAssertEqual(times[1] - times[0], 30); XCTAssertEqual(times[2] - times[1], 30) }
        XCTAssertEqual(moved.curveKeys.filter { $0.property != Int(selected.curveProperty) }, before.curveKeys.filter { $0.property != Int(selected.curveProperty) })
        try undo()
        _ = try awaitSnapshot("One undo restores the whole key selection") { $0.curveKeys == before.curveKeys }
    }

    /// Seleção de keyframes entre PROPRIEDADES na timeline (par do Android
    /// TimelineGesturesTest.multiSelectedKeysAcrossPropertiesMoveDeleteAndDuplicateTogether):
    /// Posição X (0, 30) e Escala X (15, 45), trilhas abertas, modo "Selecionar",
    /// um keyframe de cada trilha; arrastar um move os dois num passo de desfazer;
    /// Excluir e Duplicar agem na seleção inteira.
    func testDiagonalBoundaryDragMovesLinkedScaleAndPersistsAfterRelease() throws {
        let before = try launch("timeline-linked-scale")
        XCTAssertEqual(before.curveKeys.filter { [3, 4].contains($0.property) }.count, 6)
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        let f = timeline.frame
        // Start within the diamond's touch area, on the white cap. The first
        // motion is deliberately diagonal; it must not trim or scrub instead.
        let start = CGPoint(x: f.midX - 8, y: f.minY + 61)
        let end = CGPoint(x: start.x + 16 * 80 / 30, y: start.y + 30)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end))
        func moved(_ state: Snapshot) -> Bool {
            [3, 4].allSatisfy { property in state.curveKeys.contains { $0.property == property && $0.time == 16 } }
        }
        let after = try awaitSnapshot("Both linked axes remain at the exact release frame", matching: moved)
        XCTAssertFalse(after.curveKeys.contains { [3, 4].contains($0.property) && $0.time == 0 })
        XCTAssertEqual(after.playhead, before.playhead)
        RunLoop.current.run(until: Date().addingTimeInterval(0.6))
        XCTAssertTrue(moved(try snapshot()))
        try undo()
        _ = try awaitSnapshot("One undo restores both axes") { state in
            [3, 4].allSatisfy { property in state.curveKeys.contains { $0.property == property && $0.time == 0 } }
        }
    }

    func testTimelineMultiSelectsKeysAcrossPropertiesMovesDeletesAndDuplicates() throws {
        let before = try launch("timeline-keys")
        XCTAssertEqual(before.curveKeys.count, 4)
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        let frame = timeline.frame
        // Geometria (pt): fileiras a partir de 44, fileira 32, trilhas de 16 com o losango no meio.
        // Abertas: Transform (76), Position X (92), Scale X (108). Cabeçote no frame 30
        // (a vista É o cabeçote): 80 pt/s = 8/3 pt por frame a partir do centro.
        let positionY: CGFloat = frame.minY + 100
        let scaleY: CGFloat = frame.minY + 116
        // A vista é o cabeçote: lê o quadro REAL (a fixture pode não estar no 30).
        func keyX(_ f: Int) -> CGFloat {
            let playhead: Int64 = (try? snapshot())?.playhead ?? 30
            return frame.midX + CGFloat(Int64(f) - playhead) * 80 / 30
        }
        func has(_ state: Snapshot, _ property: Int, _ time: Int) -> Bool {
            state.curveKeys.contains { $0.property == property && $0.time == time }
        }
        // Abrir as trilhas pelo quadradinho do tipo na pílula (x 32..54; o olho é
        // x < 28; a pílula vai até 78, depois é o corpo do clipe).
        coordinate(CGPoint(x: frame.minX + 43, y: frame.minY + 62)).tap()
        func selectPositionAndScale() throws {
            // Toque simples: só a Posição X @30 (abre a curva; timeline compacta).
            coordinate(CGPoint(x: keyX(30), y: positionY)).tap()
            _ = try awaitSnapshot("Plain tap selects one timeline key") { $0.keySelectionCount == 1 && $0.sheet == "curve" }
            let select = app.buttons["timeline.keys.select"].firstMatch
            XCTAssertTrue(select.waitForExistence(timeout: 5))
            XCTAssertGreaterThanOrEqual(select.frame.height, 44)
            select.tap()
            _ = try awaitSnapshot("Select mode closes the panel") { $0.keySelectMode == true && $0.sheet == "none" }
            // A timeline voltou alta com as trilhas abertas: soma a Escala X @45.
            coordinate(CGPoint(x: keyX(45), y: scaleY)).tap()
            _ = try awaitSnapshot("Scale key joins the selection") { $0.keySelectionCount == 2 }
        }

        // --- Arrastar um move os dois -------------------------------------------------
        try selectPositionAndScale()
        coordinate(CGPoint(x: keyX(30), y: positionY)).press(forDuration: 0.05,
            thenDragTo: coordinate(CGPoint(x: keyX(40), y: positionY)), withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("Both selected keys move together") {
            !has($0, 0, 30) && $0.curveKeys.count == 4
        }
        let position = moved.curveKeys.filter { $0.property == 0 && $0.time != 0 }.map(\.time)
        XCTAssertEqual(position.count, 1)
        let delta = (position.first ?? 30) - 30
        XCTAssertGreaterThan(delta, 0)
        XCTAssertTrue(has(moved, 3, 45 + delta), "Scale key moves by the same delta")
        XCTAssertTrue(has(moved, 0, 0)); XCTAssertTrue(has(moved, 3, 15))
        XCTAssertEqual(moved.keySelectionCount, 2)
        try undo()
        _ = try awaitSnapshot("One undo restores both properties") { $0.curveKeys == before.curveKeys }

        // --- Excluir ---------------------------------------------------------------------
        try selectPositionAndScale()
        let delete = app.buttons["timeline.keys.delete"].firstMatch
        XCTAssertTrue(delete.waitForExistence(timeout: 5)); delete.tap()
        let deleted = try awaitSnapshot("Delete removes the whole selection") { $0.curveKeys.count == 2 }
        XCTAssertTrue(has(deleted, 0, 0)); XCTAssertTrue(has(deleted, 3, 15))
        XCTAssertEqual(deleted.keySelectionCount, -1)
        try undo()
        _ = try awaitSnapshot("Undo restores deleted keys") { $0.curveKeys == before.curveKeys }

        // --- Duplicar: cópia 1 frame depois do último (âncora 30 → 46) ----------------------
        try selectPositionAndScale()
        let duplicate = app.buttons["timeline.keys.duplicate"].firstMatch
        XCTAssertTrue(duplicate.waitForExistence(timeout: 5)); duplicate.tap()
        let duplicated = try awaitSnapshot("Duplicate pastes after the last selected key") { $0.curveKeys.count == 6 }
        XCTAssertTrue(has(duplicated, 0, 46)); XCTAssertTrue(has(duplicated, 3, 61))
        XCTAssertEqual(duplicated.keySelectionCount, 2)
        try undo()
        _ = try awaitSnapshot("Undo removes the duplicates") { $0.curveKeys == before.curveKeys }
    }

    func testHoldingLayerBodyReordersAndOneUndoRestoresOrder() throws {
        let before = try launch("timeline-reorder")
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        let frame = timeline.frame
        // Meio da 1ª barra; 96 = 3 fileiras de 32.
        let start = CGPoint(x: frame.midX + 40, y: frame.minY + 62)
        let end = CGPoint(x: start.x, y: start.y + 96)
        coordinate(start).press(forDuration: 0.7, thenDragTo: coordinate(end),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("Layer body hold changes stacking order") {
            $0.layerOrder != before.layerOrder && $0.sheet == "addBar"
        }
        XCTAssertEqual(Set(moved.layerOrder), Set(before.layerOrder))
        XCTAssertEqual(moved.primaryID, before.layerOrder.first)
        XCTAssertEqual(timeline.frame.height, frame.height, accuracy: 1)
        try undo()
        _ = try awaitSnapshot("One undo restores the entire original stacking order") {
            $0.layerOrder == before.layerOrder && $0.canRedo
        }
    }

    /// "Às vezes a camada é escolhida e vai junto": uma rolagem um pouco torta
    /// (dx > dy por pouco) sobre um clipe NÃO escolhido era classificada como
    /// mover, e uma diagonal depois do toque longo levantava a camada. Nenhuma
    /// das duas pode escolher, mover ou reordenar.
    func testSlightlyDiagonalSwipeOnLayerBodyNeverSelectsMovesOrReorders() throws {
        let before = try launch("timeline-reorder")
        app.buttons["Back (clear the selection)"].firstMatch.tap()
        let timeline = app.otherElements["aurea.parity.timeline"].firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        let cleared = try awaitSnapshot("Selection is cleared before the swipe") { $0.selectionCount == 0 }
        let frame = timeline.frame
        // First row, inside the clip body (bar at 50..76), away from its trim handles; ≈ 40° below horizontal.
        let start = CGPoint(x: frame.midX + 40, y: frame.minY + 62)
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(CGPoint(x: start.x + 48, y: start.y + 40)),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        let swiped = try snapshot()
        XCTAssertEqual(swiped.selectionCount, 0, "A slightly diagonal swipe must not select the layer under the finger")
        XCTAssertEqual(swiped.layerOrder, before.layerOrder)
        XCTAssertEqual(swiped.layerStarts, cleared.layerStarts, "A slightly diagonal swipe must not move the layer")
        // After a deliberate hold, a diagonal only scrolls: neither time nor stack is clear.
        coordinate(start).press(forDuration: 0.7, thenDragTo: coordinate(CGPoint(x: start.x + 40, y: start.y + 48)),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        let held = try snapshot()
        XCTAssertEqual(held.selectionCount, 0, "A diagonal after the hold must not select the layer")
        XCTAssertEqual(held.layerOrder, before.layerOrder, "A diagonal after the hold must not reorder")
        XCTAssertEqual(held.layerStarts, cleared.layerStarts, "A diagonal after the hold must not move the layer")
    }

    func testParentToNewNullLinksBothChosenLayersAndOneUndoRemovesIt() throws {
        let before = try launch("parent-new-null")
        let beforeIDs: Set<Int64> = Set(before.layerOrder)
        // Omega chrome (área 02, P1-1): "Vincular escolhidas…" mora no Copiar e colar;
        // o popup de pai tem linhas de 40 pt e o "Novo nulo" no fim.
        let clipboard = app.buttons["transport.copyPaste"].firstMatch
        XCTAssertTrue(clipboard.waitForExistence(timeout: 5)); XCTAssertTrue(clipboard.isHittable)
        clipboard.tap()
        let open = app.buttons["copyPaste.more.link"].firstMatch
        XCTAssertTrue(open.waitForExistence(timeout: 5)); open.tap()
        let row = app.buttons["parent.newNull"].firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        XCTAssertGreaterThanOrEqual(row.frame.height, 40)
        row.tap()
        let linked = try awaitSnapshot("A new null is created and selected") {
            $0.layerCount == 3 && $0.selectionCount == 1
        }
        let nullID: Int64 = linked.primaryID
        XCTAssertFalse(beforeIDs.contains(nullID), "The selected layer must be the new null")
        let parents: [Int64] = linked.layerParents ?? []
        XCTAssertEqual(parents.count, linked.layerOrder.count)
        for index in 0..<min(parents.count, linked.layerOrder.count) {
            let id: Int64 = linked.layerOrder[index]
            let expected: Int64 = beforeIDs.contains(id) ? nullID : 0
            XCTAssertEqual(parents[index], expected, "Both chosen layers follow the new null; the null has no parent")
        }
        try undo()
        let restored = try awaitSnapshot("One undo removes the null and both links") {
            $0.layerCount == 2 && $0.canRedo
        }
        XCTAssertEqual(Set(restored.layerOrder), beforeIDs)
        let restoredParents: [Int64] = restored.layerParents ?? []
        XCTAssertEqual(restoredParents.count, 2)
        for parent in restoredParents { XCTAssertEqual(parent, 0) }
    }

    func testStaggerRowCascadesLayersInTimelineOrderAndOneUndoRestores() throws {
        let before = try launch("stagger")
        let starts: [Int64] = before.layerStarts ?? []
        XCTAssertEqual(starts.count, 3)
        XCTAssertEqual(Set(starts).count, 1, "The fixture starts all three layers together")
        let base: Int64 = starts.first ?? 0
        let step = app.staticTexts["stagger.step"].firstMatch
        XCTAssertTrue(step.waitForExistence(timeout: 5))
        let apply = app.buttons["stagger.layers"].firstMatch
        XCTAssertTrue(apply.waitForExistence(timeout: 5))
        if !apply.isHittable { app.scrollViews["timeline.batch.tools"].firstMatch.swipeUp() }
        XCTAssertTrue(apply.isHittable)
        XCTAssertGreaterThanOrEqual(apply.frame.height, 44)
        apply.tap()
        let staggered = try awaitSnapshot("Layers cascade by 3 frames in timeline order") {
            ($0.layerStarts ?? []) == [base, base + 3, base + 6]
        }
        XCTAssertEqual(staggered.layerOrder, before.layerOrder, "Staggering never reorders the stack")
        try undo()
        _ = try awaitSnapshot("One undo restores every start") {
            ($0.layerStarts ?? []) == starts && $0.canRedo
        }
        let keys = app.buttons["stagger.keys"].firstMatch
        XCTAssertTrue(keys.waitForExistence(timeout: 5))
        keys.tap()
        _ = try awaitSnapshot("Keys-only stagger keeps every bar in place") {
            ($0.layerStarts ?? []) == starts
        }
    }

    func testTimingArrangementDistributesUnequalClipsAndUndoesOnce() throws {
        let before = try launch("timeline-arrangement")
        XCTAssertEqual(before.layerStarts, [10, 12, 71])
        XCTAssertEqual(before.layerEnds, [20, 37, 78])
        let starts = app.buttons["timeline.arrange.3"].firstMatch
        XCTAssertTrue(starts.waitForExistence(timeout: 5))
        XCTAssertTrue(starts.isHittable)
        XCTAssertGreaterThanOrEqual(starts.frame.height, 44)
        starts.tap()
        let distributed = try awaitSnapshot("Starts are evenly spaced; durations are preserved") {
            $0.layerStarts == [10, 41, 71] && $0.layerEnds == [20, 66, 78]
        }
        XCTAssertEqual(distributed.layerOrder, before.layerOrder)
        try undo()
        _ = try awaitSnapshot("One undo restores all intervals") {
            $0.layerStarts == before.layerStarts && $0.layerEnds == before.layerEnds
        }
        let gaps = app.buttons["timeline.arrange.4"].firstMatch
        XCTAssertTrue(gaps.isHittable); gaps.tap()
        _ = try awaitSnapshot("Equal gaps preserve unequal clip lengths") {
            $0.layerStarts == [10, 33, 71] && $0.layerEnds == [20, 58, 78]
        }
        try undo()
        _ = try awaitSnapshot("Gap arrangement undoes once") {
            $0.layerStarts == before.layerStarts && $0.layerEnds == before.layerEnds
        }
    }

    func testTransformToolsKeepFingerSizedTargets() throws {
        _ = try launch("transform")
        let modes = app.descendants(matching: .any)
        let first = modes.matching(identifier: "aurea.panel.mode.0").firstMatch
        XCTAssertTrue(first.waitForExistence(timeout: 5))
        XCTAssertGreaterThanOrEqual(first.frame.width, 44)
        XCTAssertGreaterThanOrEqual(first.frame.height, 44)
        let tools = app.scrollViews["aurea.panel.tools"].firstMatch
        let last = modes.matching(identifier: "aurea.panel.mode.5").firstMatch
        if !last.isHittable && tools.exists { tools.swipeUp() }
        XCTAssertTrue(last.isHittable)
        XCTAssertGreaterThanOrEqual(last.frame.height, 44)
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "Transform controls at usable size"; screenshot.lifetime = .keepAlways
        add(screenshot)
    }

    func testGizmoXDoesNotRewriteYOrZAnimation() throws {
        let before = try launch("curve-isolation")
        XCTAssertEqual(before.stageGizmo.count,8)
        let raw = stride(from:0,to:8,by:2).map {
            screenPoint(x:before.stageGizmo[$0],y:before.stageGizmo[$0+1],snapshot:before)
        }
        let extent = (1...3).map { hypot(raw[$0].x-raw[0].x,raw[$0].y-raw[0].y) }.max() ?? 0
        XCTAssertGreaterThan(extent,0)
        let start = CGPoint(x:raw[0].x+(raw[1].x-raw[0].x)*80/max(extent,0.001),
                            y:raw[0].y+(raw[1].y-raw[0].y)*80/max(extent,0.001))
        let end = CGPoint(x:start.x+30,y:start.y)
        try requireInsideStage(start,end)
        coordinate(start).press(forDuration:0.05,thenDragTo:coordinate(end),withVelocity:.slow,thenHoldForDuration:0.1)
        let changed = try awaitSnapshot("X gizmo changes X track") { $0.curveKeys != before.curveKeys }
        XCTAssertEqual(before.curveKeys.filter { $0.property != 0 },changed.curveKeys.filter { $0.property != 0 })
        try undo()
        _ = try awaitSnapshot("Undo restores gizmo animation") { $0.curveKeys == before.curveKeys }
    }

    /// Stage.kt gizmoGesture parity: girar/escala mexem só no eixo tocado,
    /// nunca na posição; o centro da escala é uniforme; um passo de desfazer.
    func testGizmoRotateAndScaleToolsEditOnlyTheirAxes() throws {
        let before = try launch("curve-null")
        let tool = app.buttons["stage.gizmo.tool"].firstMatch
        XCTAssertTrue(tool.waitForExistence(timeout: 5)); tool.tap()   // Mover -> Girar
        let rotating = try awaitSnapshot("Rotate tool shows the gizmo") { $0.stageGizmo.count == 8 }
        func handle(_ s: Snapshot, _ axis: Int) -> (CGPoint, CGPoint) {
            let raw = stride(from: 0, to: 8, by: 2).map { screenPoint(x: s.stageGizmo[$0], y: s.stageGizmo[$0 + 1], snapshot: s) }
            let extent = max((1...3).map { hypot(raw[$0].x - raw[0].x, raw[$0].y - raw[0].y) }.max() ?? 0, 0.001)
            let direction = CGPoint(x: (raw[axis + 1].x - raw[0].x) / extent, y: (raw[axis + 1].y - raw[0].y) / extent)
            return (CGPoint(x: raw[0].x + direction.x * 80, y: raw[0].y + direction.y * 80), raw[0])
        }
        let (xTip, _) = handle(rotating, 0)
        let xEnd = CGPoint(x: xTip.x, y: xTip.y + 60)
        try requireInsideStage(xTip, xEnd)
        coordinate(xTip).press(forDuration: 0.05, thenDragTo: coordinate(xEnd), withVelocity: .slow, thenHoldForDuration: 0.1)
        let rotated = try awaitSnapshot("Rotate X handle changes only Rotation X") {
            !$0.isManipulating && abs($0.detail.rotation[0] - before.detail.rotation[0]) > 5
        }
        XCTAssertEqual(rotated.detail.rotation[1], before.detail.rotation[1], accuracy: 0.0001)
        XCTAssertEqual(rotated.detail.rotation[2], before.detail.rotation[2], accuracy: 0.0001)
        XCTAssertEqual(rotated.detail.position, before.detail.position)
        XCTAssertEqual(rotated.detail.scale, before.detail.scale)
        try undo()
        _ = try awaitSnapshot("One undo restores rotation") { $0.detail.rotation == before.detail.rotation }

        tool.tap()   // Girar -> Escala
        let scaling = try awaitSnapshot("Scale tool shows the gizmo") { $0.stageGizmo.count == 8 }
        let (yTip, origin) = handle(scaling, 1)
        let along = CGPoint(x: (yTip.x - origin.x) / 80 * 50, y: (yTip.y - origin.y) / 80 * 50)
        let yEnd = CGPoint(x: yTip.x + along.x, y: yTip.y + along.y)
        try requireInsideStage(yTip, yEnd)
        coordinate(yTip).press(forDuration: 0.05, thenDragTo: coordinate(yEnd), withVelocity: .slow, thenHoldForDuration: 0.1)
        let scaledY = try awaitSnapshot("Scale Y handle grows only Scale Y") {
            !$0.isManipulating && $0.detail.scale[1] > before.detail.scale[1] + 0.05
        }
        XCTAssertEqual(scaledY.detail.scale[0], before.detail.scale[0], accuracy: 0.0001)
        XCTAssertEqual(scaledY.detail.scale[2], before.detail.scale[2], accuracy: 0.0001)
        XCTAssertEqual(scaledY.detail.position, before.detail.position)
        let centerEnd = CGPoint(x: origin.x + 60, y: origin.y)   // dx − dy > 0 cresce; fica dentro do preview
        try requireInsideStage(origin, centerEnd)
        coordinate(origin).press(forDuration: 0.05, thenDragTo: coordinate(centerEnd), withVelocity: .slow, thenHoldForDuration: 0.1)
        let uniform = try awaitSnapshot("Center square scales XY together (Z follows X)") {
            !$0.isManipulating && $0.detail.scale[0] > scaledY.detail.scale[0] + 0.05
        }
        let factor = uniform.detail.scale[0] / scaledY.detail.scale[0]
        XCTAssertEqual(uniform.detail.scale[1] / scaledY.detail.scale[1], factor, accuracy: 0.001)
        // Regra 3D (GestureMath.hpp): a escala Z é relativa ao X, então a escala
        // uniforme NÃO multiplica o Z guardado — a profundidade visível já cresce com o X.
        XCTAssertEqual(uniform.detail.scale[2], scaledY.detail.scale[2], accuracy: 0.0001)
        let initialDepth = scaledY.detail.scale[0] * scaledY.detail.scale[2]
        let scaledDepth = uniform.detail.scale[0] * uniform.detail.scale[2]
        XCTAssertEqual(scaledDepth / initialDepth, factor, accuracy: 0.001)
        XCTAssertEqual(uniform.detail.position, before.detail.position)
        try undo()
        _ = try awaitSnapshot("Undo uniform scale") { $0.detail.scale == scaledY.detail.scale }
        try undo()
        _ = try awaitSnapshot("Undo Y scale") { $0.detail.scale == before.detail.scale }
    }

    /// Cena 3D: arrastar um nulo com Posição ANIMADA grava keyframe no cabeçote
    /// (quadro 30) e deixa a pose do quadro 0 como estava. Antes a cena forçava
    /// "deslocar a curva inteira" e nenhum keyframe era marcado ali.
    func testDraggingAnimatedNullInSceneKeysThePlayheadAndKeepsFirstPose() throws {
        let before = try launch("scene-keyframe")
        XCTAssertEqual(before.corePlayhead, 30)
        let first = before.curveKeys.filter { $0.time == 0 }
        XCTAssertEqual(first.count, 3, "Position X/Y/Z are keyed at frame 0 by the fixture")
        XCTAssertEqual(before.stageGizmo.count, 8)
        // Cena 3D (build 2129, as duas plataformas): 1 dedo NO objeto gira; a seta
        // do gizmo continua movendo um eixo só. Arrasta a ponta da seta X, como
        // o usuário move o nulo com um dedo (projetada pela câmera da cena).
        let raw = stride(from: 0, to: 8, by: 2).map { screenPoint(x: before.stageGizmo[$0], y: before.stageGizmo[$0 + 1], snapshot: before) }
        let extent = max((1...3).map { hypot(raw[$0].x - raw[0].x, raw[$0].y - raw[0].y) }.max() ?? 0, 0.001)
        let direction = CGPoint(x: (raw[1].x - raw[0].x) / extent, y: (raw[1].y - raw[0].y) / extent)
        let tip = CGPoint(x: raw[0].x + direction.x * 80, y: raw[0].y + direction.y * 80)
        let end = CGPoint(x: tip.x + direction.x * 40, y: tip.y + direction.y * 40)
        try requireInsideStage(tip, end)
        coordinate(tip).press(forDuration: 0.05, thenDragTo: coordinate(end),
                             withVelocity: .slow, thenHoldForDuration: 0.1)
        // The projected X handle changes only world X. Auto-Key intentionally
        // skips unchanged axes rather than adding redundant Y/Z hold keys.
        let keyed = try awaitSnapshot("Dragging the animated null in the scene keys frame 30") {
            !$0.isManipulating && $0.curveKeys.contains { $0.property == 0 && $0.time == 30 }
        }
        let xKey = try XCTUnwrap(keyed.curveKeys.first { $0.property == 0 && $0.time == 30 })
        XCTAssertEqual(xKey.value, keyed.detail.position[0], accuracy: 0.01)
        XCTAssertGreaterThan(abs(keyed.detail.position[0] - before.detail.position[0]), 0.01)
        XCTAssertEqual(keyed.detail.position[1], before.detail.position[1], accuracy: 0.0001)
        XCTAssertEqual(keyed.detail.position[2], before.detail.position[2], accuracy: 0.0001)
        for property in [1, 2] {
            XCTAssertEqual(keyed.curveKeys.filter { $0.property == property },
                           before.curveKeys.filter { $0.property == property },
                           "Unchanged axis \(property) must keep its entire curve")
        }
        XCTAssertEqual(keyed.curveKeys.count, before.curveKeys.count + 1)
        XCTAssertEqual(keyed.curveKeys.filter { $0.time == 0 }, first, "The frame-0 pose must not move")
        try undo()
        _ = try awaitSnapshot("One undo removes the scene keyframe") { $0.curveKeys == before.curveKeys }
    }

    func testText3DSelectionFollowsCoreBoundsAndGizmoDrag() throws {
        let before = try launch("text-3d")
        // Model3D may have no projected core corners. Its displayed selection
        // must still enclose the real silhouette around the model pivot.
        // Read dimensions from the core; font/platform metrics are not fixed.
        try assertText3DSelectionBounds(before)
        XCTAssertEqual(before.stageGizmo.count, 8)
        let raw = stride(from: 0, to: 8, by: 2).map {
            screenPoint(x: before.stageGizmo[$0], y: before.stageGizmo[$0 + 1], snapshot: before)
        }
        let extent = (1...3).map { hypot(raw[$0].x - raw[0].x, raw[$0].y - raw[0].y) }.max() ?? 0
        XCTAssertGreaterThan(extent, 0)
        let start = CGPoint(x: raw[0].x + (raw[1].x - raw[0].x) * 80 / max(extent, 0.001),
                            y: raw[0].y + (raw[1].y - raw[0].y) * 80 / max(extent, 0.001))
        let end = CGPoint(x: start.x + 40, y: start.y)
        try requireInsideStage(start, end)
        // Touch the actual X-axis tip, avoiding text holes and overlapping
        // rotation/scale handles. The application performs the engine command.
        coordinate(start).press(forDuration: 0.05, thenDragTo: coordinate(end),
                                withVelocity: .slow, thenHoldForDuration: 0.1)
        let moved = try awaitSnapshot("3D gizmo changes the real layer position") {
            !$0.isManipulating && $0.detail.position[0] > before.detail.position[0] + 1
        }
        XCTAssertEqual(moved.primaryID, before.primaryID)
        XCTAssertEqual(moved.detail.position[1], before.detail.position[1], accuracy: 0.01)
        XCTAssertEqual(moved.detail.position[2], before.detail.position[2], accuracy: 0.01)
        assertVector(moved.detail.scale, equals: before.detail.scale)
        assertVector(moved.detail.rotation, equals: before.detail.rotation)
        try assertText3DSelectionBounds(moved)
        try undo()
        let restored = try awaitSnapshot("One undo restores the 3D gizmo move") { self.sameTransform($0, before) && $0.canRedo }
        try assertText3DSelectionBounds(restored)
    }

    private func assertText3DSelectionBounds(_ state: Snapshot) throws {
        let c = state.stageCorners
        guard c.count == 8, state.detail.anchor.count == 3 else {
            XCTFail("The actual stage geometry was not exposed by the Debug probe")
            throw ProbeError.geometry
        }
        assertVector(state.detail.rotation, equals: [0, 0, 0])
        let xs = stride(from: 0, to: 8, by: 2).map { c[$0] }
        let ys = stride(from: 1, to: 8, by: 2).map { c[$0] }
        let width = (xs.max() ?? 0) - (xs.min() ?? 0)
        let height = (ys.max() ?? 0) - (ys.min() ?? 0)
        XCTAssertGreaterThan(width, 0)
        XCTAssertGreaterThan(height, 0)
        XCTAssertEqual(width, state.detail.sourceSize[0] * abs(state.detail.scale[0]), accuracy: 0.01)
        XCTAssertEqual(height, state.detail.sourceSize[1] * abs(state.detail.scale[1]), accuracy: 0.01)
        XCTAssertEqual(xs.reduce(0, +) / 4,
                       state.detail.position[0] - state.detail.anchor[0] * state.detail.scale[0], accuracy: 0.01)
        XCTAssertEqual(ys.reduce(0, +) / 4,
                       state.detail.position[1] - state.detail.anchor[1] * state.detail.scale[1], accuracy: 0.01)
        for i in 0..<4 {
            let point = screenPoint(x: c[i * 2], y: c[i * 2 + 1], snapshot: state)
            try requireInsideStage(point)
        }
    }

    private func launch(_ scene: String) throws -> Snapshot {
        runID = UUID().uuidString
        app = XCUIApplication(bundleIdentifier: "com.aurea.aurea")
        if ["motion-blur-export", "simple-text-export", "multiple-text-exports", "video-text-export"].contains(scene) {
            // Reproduce the measured device budget from the failed Metal run,
            // independently of the free RAM on this particular CI runner.
            app.launchArguments.append("--aurea-memory-budget-mb=163")
        }
        app.launchEnvironment["AUREA_PARITY_SCENE"] = scene
        app.launchEnvironment["AUREA_UI_TEST_PROBE"] = "1"
        app.launchEnvironment["AUREA_UI_TEST_RUN_ID"] = runID
        if ["video-move", "playback-stress", "clip-edit", "video-text-export"].contains(scene) { app.launchEnvironment["AUREA_PARITY_EXPORT"] = "1" }
        let preparationTimeout: TimeInterval = ["video-move", "playback-stress", "clip-edit", "video-text-export"].contains(scene) ? 120 : 30
        app.launch()
        guard stage.waitForExistence(timeout: preparationTimeout) else {
            XCTFail("Read-only DEBUG preview probe is missing; inspect the app configuration and INTEGRATION.md")
            throw ProbeError.missing
        }
        let state = try awaitSnapshot("Core fixture ready for \(scene)", timeout: preparationTimeout) {
            $0.ready && $0.scene == scene && $0.runID == self.runID
        }
        XCTAssertTrue(state.coreStarted, state.coreError)
        if scene == "playback-stress" { XCTAssertGreaterThanOrEqual(state.layerCount, 3) }
        else if scene == "video-text-export" { XCTAssertEqual(state.layerCount, 2) }
        else if scene == "timeline-reorder" { XCTAssertEqual(state.layerCount, 8) }
        else if scene == "manual-android-project" { XCTAssertEqual(state.layerCount, 14) }
        else if scene == "parent-new-null" { XCTAssertEqual(state.layerCount, 2) }
        else if scene == "null-link" { XCTAssertEqual(state.layerCount, 5) }
        else if scene == "stagger" || scene == "timeline-arrangement" { XCTAssertEqual(state.layerCount, 3) }
        else { XCTAssertEqual(state.layerCount, 1) }
        let expectedSelection: Int = scene == "parent-new-null" ? 2 : (["stagger", "timeline-arrangement"].contains(scene) ? 3 : 1)
        XCTAssertEqual(state.selectionCount, expectedSelection)
        XCTAssertGreaterThan(state.primaryID, 0)
        XCTAssertEqual(state.detail.position.count, 3)
        XCTAssertEqual(state.detail.scale.count, 3)
        XCTAssertEqual(state.detail.rotation.count, 3)
        XCTAssertEqual(state.detail.corners.count, 8)
        XCTAssertEqual(state.detail.sourceSize.count, 2)
        // "effects": camada sem efeito abre direto na tela cheia "Adicionar efeito",
        // que cobre o palco de propósito.
        // Omega conteúdo (área 06): desenho e Editar pontos cobrem o palco com o próprio gesto.
        if !["effects", "text-edit-2d", "text-edit-3d", "content-drawing", "content-points"].contains(scene) { XCTAssertTrue(stage.isHittable) }
        attach("Initial core probe", stage.value as? String ?? "missing")
        return state
    }

    private func snapshot() throws -> Snapshot {
        guard let json = stage.value as? String, let data = json.data(using: .utf8) else { throw ProbeError.missing }
        return try JSONDecoder().decode(Snapshot.self, from: data)
    }

    private func awaitSnapshot(_ description: String, timeout: TimeInterval = 6,
                               matching predicate: @MainActor (Snapshot) -> Bool) throws -> Snapshot {
        let deadline = Date().addingTimeInterval(timeout)
        repeat {
            if stage.exists, let value = try? snapshot(), predicate(value) { return value }
            RunLoop.current.run(until: Date().addingTimeInterval(0.05))
        } while Date() < deadline
        attach("Timed-out probe: \(description)", stage.value as? String ?? "missing")
        XCTFail(description)
        throw ProbeError.timedOut
    }

    /// Omega painel (P1-11): abre o ⋯ do editor de curva (modos, copiar, colar…).
    private func openCurveMenu() {
        let more = app.buttons["curve.menu"].firstMatch
        XCTAssertTrue(more.waitForExistence(timeout: 5))
        more.tap()
    }

    private func undo() throws {
        // Existing source: ToolbarView -> editor_desfazer; parity setup forces .en.
        let undo = app.buttons["Undo"].firstMatch
        guard undo.waitForExistence(timeout: 5), undo.isEnabled, undo.isHittable else {
            XCTFail("The existing Undo transport control is not available")
            throw ProbeError.missing
        }
        undo.tap()
    }

    private func coordinate(_ point: CGPoint) -> XCUICoordinate {
        app.coordinate(withNormalizedOffset: .zero).withOffset(CGVector(dx: point.x - app.frame.minX, dy: point.y - app.frame.minY))
    }

    private func bodyCenter(_ state: Snapshot) -> CGPoint {
        let c = state.detail.corners
        return screenPoint(x: (c[0] + c[2] + c[4] + c[6]) / 4,
                           y: (c[1] + c[3] + c[5] + c[7]) / 4, snapshot: state)
    }

    private func screenPoint(x: Double, y: Double, snapshot s: Snapshot) -> CGPoint {
        let frame = stage.frame
        let fit = min(frame.width / CGFloat(s.compositionWidth), frame.height / CGFloat(s.compositionHeight))
        return CGPoint(x: frame.midX + CGFloat(x - s.compositionWidth / 2) * fit,
                       y: frame.midY + CGFloat(y - s.compositionHeight / 2) * fit)
    }

    private func requireInsideStage(_ points: CGPoint...) throws {
        guard points.allSatisfy({ stage.frame.insetBy(dx: 8, dy: 8).contains($0) }) else {
            XCTFail("Fixture gesture endpoints are outside the real preview; inspect its frame")
            throw ProbeError.geometry
        }
    }

    private func distance(_ a: [Double], _ b: [Double]) -> Double {
        guard a.count == b.count else { return .infinity }
        return sqrt(zip(a, b).reduce(0) { $0 + pow($1.0 - $1.1, 2) })
    }

    private func sameVector(_ a: [Double], _ b: [Double]) -> Bool {
        a.count == b.count && zip(a, b).allSatisfy { abs($0.0 - $0.1) <= 0.01 }
    }

    private func sameTransform(_ a: Snapshot, _ b: Snapshot) -> Bool {
        sameVector(a.detail.position, b.detail.position) && sameVector(a.detail.scale, b.detail.scale) && sameVector(a.detail.rotation, b.detail.rotation)
    }

    private func assertVector(_ a: [Double], equals b: [Double], file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertEqual(a.count, b.count, file: file, line: line)
        for (first, second) in zip(a, b) { XCTAssertEqual(first, second, accuracy: 0.01, file: file, line: line) }
    }

    private func assertTransform(_ a: Snapshot, equals b: Snapshot, file: StaticString = #filePath, line: UInt = #line) {
        assertVector(a.detail.position, equals: b.detail.position, file: file, line: line)
        assertVector(a.detail.scale, equals: b.detail.scale, file: file, line: line)
        assertVector(a.detail.rotation, equals: b.detail.rotation, file: file, line: line)
    }

    private func attach(_ name: String, _ value: String) {
        let attachment = XCTAttachment(string: value)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
    }

    private enum ProbeError: Error { case missing, timedOut, geometry }
    private struct Snapshot: Decodable {
        let playbackReport: String
        let processFootprintBytes: Double
        let playing: UInt32
        let previewLastError: Int?
        let previewDroppedFrames: UInt64?
        let previewBufferStatus: UInt32?
        let compositionDuration: Int64?
        let modelRevision: UInt32?
        let runID: String
        let scene: String
        let ready: Bool
        let coreStarted: Bool
        let coreError: String
        let layerCount: Int
        let layerOrder: [Int64]
        let layerParents: [Int64]?
        let layerStarts: [Int64]?
        let textAnimatorCount: Int?
        let textTransformOffset: [Double]?
        let layerNames: [String]?
        let layerCenters: [[Double]]?
        let layerEnds: [Int64]?
        let markerCount: Int
        let missingAssets: Int
        let curveKeys: [CurveKey]
        let editMode: Bool
        let coreEditMode: Bool
        let effectCount: Int
        let rasterEffectId: UInt32?
        let rasterDepth: Double?
        let projectName: String?
        let projectFile: String?
        let projectProbe: ProjectProbe?
        let clipTimeRemap: [Double]
        let textGlyphLayout: Bool
        let textSurfaceFinish: Int
        let sheet: String
        let curveProperty: UInt32
        let curveParam: UInt32
        let primaryID: Int64
        let selectionCount: Int
        let keySelectionCount: Int?
        let keySelectMode: Bool?
        let isManipulating: Bool
        let canRedo: Bool
        let playhead: Int64
        let corePlayhead: Int64
        let previewBufferRanges: [[Int64]]?
        let motionBlurSettings: [Double]?
        let compositionWidth: Double
        let compositionHeight: Double
        let detail: Detail
        let publishedDetail: Detail?
        let shapeParams: [Double]
        let stageCorners: [Double]
        let stageGizmo: [Double]
    }
    private struct ProjectProbe: Decodable {
        let formatVersion: Int
        let missingRejected: Bool
        let missingCode: Int
        let missingDetail: String
        let reopened: Bool
        let successClearedError: Bool
    }
    private struct CurveKey: Decodable, Equatable {
        let property: Int
        let time: Int
        let interpolation: Int
        let value: Double
    }
    /// Sem camada escolhida o probe manda `detail` vazio ({}): os campos voltam
    /// com o padrão para o resto do snapshot (seleção, pilha, keyframes) ainda
    /// ser lido. `launch` segue exigindo a geometria real da camada escolhida.
    private struct Detail: Decodable {
        let animatedMask: UInt64
        let kind: UInt32
        let startFrame: Int64
        let endFrame: Int64
        let localPlayhead: Int64
        let position: [Double]
        let scale: [Double]
        let rotation: [Double]
        let corners: [Double]
        let sourceSize: [Double]
        let anchor: [Double]
        private enum CodingKeys: String, CodingKey {
            case animatedMask, kind, startFrame, endFrame, localPlayhead, position, scale, rotation, corners, sourceSize, anchor
        }
        init(from decoder: Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            animatedMask = try c.decodeIfPresent(UInt64.self, forKey: .animatedMask) ?? 0
            kind = try c.decodeIfPresent(UInt32.self, forKey: .kind) ?? 0
            startFrame = try c.decodeIfPresent(Int64.self, forKey: .startFrame) ?? 0
            endFrame = try c.decodeIfPresent(Int64.self, forKey: .endFrame) ?? 0
            localPlayhead = try c.decodeIfPresent(Int64.self, forKey: .localPlayhead) ?? 0
            position = try c.decodeIfPresent([Double].self, forKey: .position) ?? []
            scale = try c.decodeIfPresent([Double].self, forKey: .scale) ?? []
            rotation = try c.decodeIfPresent([Double].self, forKey: .rotation) ?? []
            corners = try c.decodeIfPresent([Double].self, forKey: .corners) ?? []
            sourceSize = try c.decodeIfPresent([Double].self, forKey: .sourceSize) ?? []
            anchor = try c.decodeIfPresent([Double].self, forKey: .anchor) ?? []
        }
    }
}
