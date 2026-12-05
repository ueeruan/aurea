"""Check Scene 3D gesture ownership and run the Swift viewport logic on hosts with Swift."""
import pathlib
import shutil
import subprocess
import tempfile

APP = pathlib.Path(__file__).resolve().parents[1] / "app"
preview = (APP / "PreviewMetalView.swift").read_text(encoding="utf-8")
model = (APP / "AureaModel.swift").read_text(encoding="utf-8")
sculpt_model = (APP / "MotionSculptModel.swift").read_text(encoding="utf-8")
sculpt_view = (APP / "MotionSculptView.swift").read_text(encoding="utf-8")
editor = (APP / "EditorView.swift").read_text(encoding="utf-8")


def block(source, signature):
    start = source.index(signature)
    cursor = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[cursor] == "{") - (source[cursor] == "}")
        cursor += 1
    return source[start:cursor]


stage = block(preview, "func stageEvent(")
takeover = stage[stage.index("switch stageMode {"):stage.index("if stageMode == .pivot {")]
for mode, finish in [
    (".gizmo", "finishStageEdit()"),
    (".rigPose, .rigIk", "finishRigPoseEdit()"),
    (".rigFix", "finishRigJointEdit()"),
]:
    branch = takeover.split(f"case {mode}:", 1)[1].split("case ", 1)[0]
    assert branch.index(finish) < branch.index("stageMode = .scene")

scene = block(preview, "private func sceneEvent(")
drag = block(preview, "private func dragSceneView(")
navigation = block(model, "func navigateSceneViewport(")
sculpt = block(preview, "private func sculptEvent(")
sculpt_open = block(sculpt_model, "func sculptOpen(")
sculpt_apply = block(sculpt_model, "private func sculptApply(")
sculpt_draw = block(sculpt_view, "static func draw(")
assert all(call not in scene + drag for call in ("beginEdit(", "startLayerPinch(", "stepMove("))
assert navigation.index("setSceneOrientation(") < navigation.index("engine.panSceneView(")
assert "refreshSelectedLayer(" not in navigation
assert "sceneEditor && groupInnerSelection == nil" in sculpt_open
assert sculpt_draw.index("model.cameraSculptGeometry(s)") < sculpt_draw.index("polyline(s.trail")
assert "selectsLayers: false" in sculpt and "guard selectsLayers, sceneMode == .pending" in scene
assert "timestamp: $0.timestamp" in preview and "timestamp: finger.timestamp" in sculpt
assert sculpt_apply.index("elapsed * s.fps") < sculpt_apply.index("undo()")
assert "scene.delete" in editor and "model.deleteSelectedLayers(ripple: false)" in editor
print("PASS: Scene 3D navigation owns two touches after closing edits and updates only viewport geometry")
print("PASS: Camera Sculpt is scene-only and draws projected geometry, and Scene 3D has a direct delete action")

compiler = shutil.which("swiftc")
if not compiler:
    print("SKIP: swiftc unavailable; Scene 3D gesture logic was not compiled or executed")
else:
    harness = '''
import CoreGraphics
import Foundation
final class UIView {}
final class Feedback { func selectionChanged() {} }
final class Native {
    var calls: [String] = []
    var distance: Float = 3
    var offset = CGPoint.zero
    func setSceneEditor(_ enabled: Bool, yaw: Float, pitch: Float, distance: Float) {
        precondition(enabled); self.distance = distance; calls.append("orient")
    }
    func panSceneView(dx: Float, dy: Float) { offset.x += CGFloat(dx); offset.y += CGFloat(dy); calls.append("pan") }
}
final class Model {
    final class Sculpt {
        enum Phase { case setup, ready, recording, review }
        let camera = true
        var phase: Phase = .ready
    }
    let engine = Native()
    var sceneEditor = true, sceneCameraView = false, sceneHand = false
    var sceneYaw: Float = -30, scenePitch: Float = 20, sceneDistance: Float = 3
    var scenePanTick = 0
    var primarySelection: Int64? = 1
    var selection: Set<Int64> = [1]
    var sculpt: Sculpt?
    var started = 0, samples = 0, finished = 0
    var touchTimes: [TimeInterval] = []
    var selectedLayer: (kind: Int, id: Int64)? { nil }
    func scenePick(_ point: CGPoint, radius: Float) -> Int64? { 1 }
    func select(layerId: Int64, additive: Bool) { selection = [layerId] }
    func clearSelection() { selection = [] }
    func resetSceneView() {}
    func refreshSceneViewportOverlays() {}
    func sculptBegin(_ point: CGPoint, timestamp: TimeInterval?) -> Bool {
        started += 1; touchTimes.append(timestamp ?? -1); sculpt?.phase = .recording; return true
    }
    func sculptMove(_ point: CGPoint, timestamp: TimeInterval?) { samples += 1; touchTimes.append(timestamp ?? -1) }
    func sculptFinish(timestamp: TimeInterval?) {
        if sculpt?.phase == .recording { finished += 1; touchTimes.append(timestamp ?? -1); sculpt?.phase = .review }
    }
    MODEL_METHODS
}
TOUCH_POINT
final class Subject {
    let model = Model(), snapFeedback = Feedback(), view = UIView()
    private enum SceneTouchMode { case pending, drag, navigation }
    private enum StageMode { case idle }
    private var sceneMode: SceneTouchMode = .pending
    private var stageMode: StageMode = .idle
    private var scenePair: (first: ObjectIdentifier, second: ObjectIdentifier, center: CGPoint, span: CGFloat)?
    private var sceneLast = CGPoint.zero
    private var sceneTapAt: TimeInterval = 0
    private var sceneTapPoint = CGPoint.zero
    private var stageDown = CGPoint.zero
    private var stageFinger: ObjectIdentifier?
    private var sculptFinger: ObjectIdentifier?
    private var sculptDown = CGPoint.zero
    private var sculptDownTime: TimeInterval = 0
    private var sculptStarted = false
    private var sculptNavigating = false
    func event(_ points: [StageTouchPoint]) {
        if stageFinger == nil, let first = points.first { stageFinger = first.id; stageDown = first.position }
        sceneEvent(points, view: view)
    }
    func compositionPoint(_ point: CGPoint, view: UIView) -> CGPoint { point }
    func scaleFactor(_ view: UIView) -> Float { 2 }
    func sculptTouch(_ points: [StageTouchPoint], cancelled: Bool = false) {
        precondition(sculptEvent(points, cancelled: cancelled, view: view))
    }
    STAGE_METHODS
}
let first = NSObject(), second = NSObject(), third = NSObject()
func touch(_ id: NSObject, _ x: CGFloat, _ y: CGFloat = 0, time: TimeInterval = 0) -> StageTouchPoint {
    StageTouchPoint(id: ObjectIdentifier(id), position: CGPoint(x: x, y: y), pressed: true, timestamp: time)
}
let gesture = Subject(), model = gesture.model, native = model.engine
model.sceneCameraView = true
gesture.event([touch(first, 0), touch(second, 40)])
precondition(native.calls.isEmpty && model.sceneCameraView)
gesture.event([touch(first, 0, 10), touch(second, 80, 10)])
precondition(native.calls == ["orient", "pan"] && !model.sceneCameraView)
precondition(native.offset == CGPoint(x: 40, y: 20) && native.distance == 1.5)
gesture.event([touch(first, 20, 10), touch(second, 60, 10)])
precondition(native.distance == 3)
gesture.event([touch(first, 20, 10), touch(second, 60, 10)])
precondition(native.calls == ["orient", "pan", "orient"])
gesture.event([touch(first, 90, 160), touch(third, 180, 180)])
gesture.event([touch(first, 110, 180)])
gesture.event([])
precondition(native.calls.count == 3 && model.selection == Set([1]))

let close = Subject()
close.event([touch(first, 0), touch(second, 12)])
close.event([touch(first, 0), touch(second, 20)])
precondition(close.model.sceneDistance == 3 && close.model.engine.offset.x == 8)

let orbit = Subject()
orbit.event([touch(first, 100, 100)])
orbit.event([touch(first, 120, 110)])
orbit.event([])
precondition(orbit.model.sceneYaw == -37 && orbit.model.scenePitch == 23.5 && orbit.model.selection == Set([1]))

let hand = Subject()
hand.model.sceneHand = true
hand.event([touch(first, 100, 100)])
hand.event([touch(first, 120, 110)])
precondition(hand.model.engine.offset == CGPoint(x: 40, y: 20) && hand.model.sceneYaw == -30)
let camera = Subject()
camera.model.sculpt = Model.Sculpt()
camera.sculptTouch([touch(first, 80), touch(second, 120)])
camera.sculptTouch([touch(first, 80, 10), touch(second, 160, 10)])
camera.sculptTouch([touch(first, 120, 10)])
camera.sculptTouch([])
precondition(camera.model.engine.offset == CGPoint(x: 40, y: 20) && camera.model.started == 0)
camera.sculptTouch([touch(first, 100, 100, time: 10)])
camera.sculptTouch([touch(first, 118, 100, time: 10.1)])
precondition(camera.model.samples == 1 && camera.model.started == 1)
camera.sculptTouch([touch(first, 118, 100, time: 10.1), touch(second, 160, 100, time: 10.2)])
camera.sculptTouch([touch(first, 130, 100), touch(second, 172, 100)])
camera.sculptTouch([])
precondition(camera.model.finished == 1 && camera.model.engine.offset.x == 64 && camera.model.touchTimes == [10, 10.1, 10.2])
camera.sculptTouch([touch(first, 100, 100)])
camera.sculptTouch([])
precondition(camera.model.selection == Set([1]) && camera.model.started == 1)
print("PASS: actual Swift logic pans, zooms, orbits and preserves selection across mixed touch sequences")
'''
    model_methods = "\n".join([
        block(model, "func setSceneView("),
        block(model, "private func setSceneOrientation("),
        navigation,
    ])
    harness = harness.replace("MODEL_METHODS", model_methods)
    harness = harness.replace("TOUCH_POINT", block(preview, "struct StageTouchPoint"))
    stage_methods = [scene, drag, sculpt, block(preview, "private func finishSculptTouch("),
                     block(preview, "private func endSculptNavigation(")]
    harness = harness.replace("STAGE_METHODS", "\n".join(stage_methods))
    with tempfile.TemporaryDirectory(prefix="aurea-scene-drag-") as directory:
        main = pathlib.Path(directory) / "main.swift"
        main.write_text(harness, encoding="utf-8")
        executable = str(pathlib.Path(directory) / "scene-drag")
        subprocess.run([compiler, str(main), "-o", executable], check=True)
        subprocess.run([executable], check=True)
