// =============================================================================
//  1.1.1 Motion Sculpt: the gesture becomes a few position keys with curved
//  handles (animation/MotionSculpt.hpp, engine/EngineMotionSculpt.cpp).
//  Included by test_engine.cpp.
// =============================================================================
#include "aurea/animation/MotionSculpt.hpp"
#include "aurea/timeline/SpatialPath.hpp"

#include <functional>

namespace {
namespace msc {

std::vector<sculpt::Sample> gesture(f64 seconds, f64 rate, const std::function<Vec2(f64)>& at) {
    std::vector<sculpt::Sample> s;
    for (f64 t = 0.0; t <= seconds + 1e-9; t += 1.0 / rate) {
        const Vec2 p = at(t);
        s.push_back({t, p.x, p.y});
    }
    return s;
}

f32 worst(const sculpt::Result& r) {
    f32 e = 0.0f;
    for (usize f = 0; f < r.path.size(); ++f) e = std::max(e, (sculpt::evaluate(r.keys, static_cast<f64>(f)) - r.path[f]).length());
    return e;
}

} // namespace msc
} // namespace

AUREA_TEST(MotionSculpt, StraightSteadyDragIsTwoKeys) {
    sculpt::Options o;
    o.fps = 30.0; o.frames = 30; o.base = {100, 200}; o.smoothing = 0.0f;
    const auto s = msc::gesture(1.0, 120.0, [](f64 t) { return Vec2{static_cast<f32>(500 + 300 * t), 50.0f}; });
    const auto r = sculpt::build(s, o);
    AUREA_CHECK_EQ(r.path.size(), usize{31});
    AUREA_CHECK_EQ(r.keys.size(), usize{2});
    AUREA_CHECK_NEAR(r.keys.front().pos.x, 100.0f, 0.01f);
    AUREA_CHECK_NEAR(r.keys.back().pos.x, 400.0f, 0.01f);
    AUREA_CHECK_NEAR(r.keys.back().pos.y, 200.0f, 0.01f);
    AUREA_CHECK(r.maxError < 0.5f);
}

AUREA_TEST(MotionSculptCircle, ShakyLoopBecomesFewSmoothKeys) {
    sculpt::Options o;
    o.fps = 30.0; o.frames = 60; o.base = {960, 540}; o.smoothing = 0.6f; o.detail = 0.5f;
    // A hand-drawn loop: radius 300 px with a 4 px tremor at 9 Hz.
    const auto s = msc::gesture(2.0, 120.0, [](f64 t) {
        const f64 a = t * kPi;
        return Vec2{static_cast<f32>(300 * std::sin(a) + 4 * std::sin(t * 57)), static_cast<f32>(300 - 300 * std::cos(a) + 4 * std::cos(t * 61))};
    });
    const auto r = sculpt::build(s, o);
    std::printf("[%zu keys, erro %.2f px] ", r.keys.size(), r.maxError);
    AUREA_CHECK(r.keys.size() >= 3 && r.keys.size() <= 10);
    AUREA_CHECK(r.maxError <= sculpt::tolerance(0.5f, 1.0f) + 0.01f);
    AUREA_CHECK_NEAR(r.path.front().x, 960.0f, 0.01f);   // starts where the layer is
    // Smoothing removes the tremor: the frame-to-frame turn is gentler than the raw gesture's.
    sculpt::Options raw = o;
    raw.smoothing = 0.0f;
    const auto plain = sculpt::target_path(s, raw);
    auto roughness = [](const std::vector<Vec2>& p) {
        f64 sum = 0.0;
        for (usize i = 1; i + 1 < p.size(); ++i) sum += (p[i + 1] - p[i] * 2.0f + p[i - 1]).length();
        return sum;
    };
    AUREA_CHECK(roughness(r.path) < roughness(plain) * 0.8);
}

AUREA_TEST(MotionSculptSpeed, ConstantSpeedAndIntensity) {
    sculpt::Options o;
    o.fps = 30.0; o.frames = 30; o.base = {0, 0}; o.smoothing = 0.0f;
    // Slow start, fast end.
    const auto s = msc::gesture(1.0, 120.0, [](f64 t) { return Vec2{static_cast<f32>(600 * t * t), 0.0f}; });
    o.speed = sculpt::Speed::Constant;
    const auto even = sculpt::target_path(s, o);
    AUREA_CHECK_EQ(even.size(), usize{31});
    for (usize i = 1; i < even.size(); ++i) AUREA_CHECK_NEAR(even[i].x - even[i - 1].x, 20.0f, 0.6f);
    o.speed = sculpt::Speed::Recorded;
    o.intensity = 0.5f;
    const auto half = sculpt::target_path(s, o);
    AUREA_CHECK_NEAR(half.back().x, 300.0f, 0.5f);
    AUREA_CHECK_NEAR(half[15].x, 75.0f, 1.0f);   // the timing is kept: 600 * 0.25 / 2
    // The finger left after half a second: the animation ends there.
    const auto shortS = msc::gesture(0.5, 120.0, [](f64 t) { return Vec2{static_cast<f32>(100 * t), 0.0f}; });
    AUREA_CHECK_EQ(sculpt::target_path(shortS, o).size(), usize{16});
}

AUREA_TEST(MotionSculptSpeed, FingerPausesHoldAndFastMovesStayFast) {
    sculpt::Options o;
    o.fps = 30.0; o.frames = 300; o.base = {0, 0}; o.smoothing = 0.0f;
    // Slow 100 px in 1 s, the finger stands still 1 s (no events), then 300 px in 0.25 s.
    std::vector<sculpt::Sample> s;
    for (f64 t = 0.0; t <= 1.0 + 1e-9; t += 1.0 / 120.0) s.push_back({t, 100 * t, 0});
    for (f64 t = 2.0; t <= 2.25 + 1e-9; t += 1.0 / 120.0) s.push_back({t, 100 + 1200 * (t - 2.0), 0});
    const auto p = sculpt::target_path(s, o);
    AUREA_CHECK_EQ(p.size(), usize{68});   // the animation lasts as long as the gesture (2.25 s)
    AUREA_CHECK_NEAR(p[45].x, 100.0f, 0.01f);   // 1.5 s: still standing
    AUREA_CHECK_NEAR(p[59].x, 100.0f, 0.5f);    // just before the finger moved again
    AUREA_CHECK(p[67].x - p[60].x > 250.0f);    // the fast part stays fast (7 frames)
    AUREA_CHECK_NEAR(p[15].x, 50.0f, 0.5f);     // and the slow part slow
}

AUREA_TEST(MotionSculptEngine, AppliesKeysAsOneUndoStepAndRerecordsAPartJoiningTheRest) {
    Engine engine; AUREA_CHECK(engine.initialize(headless_config()).ok());
    AUREA_CHECK(engine.new_project(1920, 1080, 30., "motion sculpt").ok());
    auto shape = engine.add_shape(0);
    AUREA_CHECK(shape.ok()); if (!shape.ok()) return;
    auto* comp = engine.project()->timeline().composition(engine.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*shape));
    l->transform.position = {400, 500, 0};
    // A swoop to the right and back up, 1 s.
    const auto s = msc::gesture(1.0, 120.0, [](f64 t) {
        return Vec2{static_cast<f32>(1000 + 800 * t), static_cast<f32>(300 + 200 * std::sin(t * kPi))};
    });
    std::vector<f64> flat;
    for (const auto& v : s) { flat.push_back(v.t); flat.push_back(v.x); flat.push_back(v.y); }
    f64 o[Engine::kMotionSculptOptions] = {0, 30, 0.3, 1.0, 0, 0.5, 0, 0, 0, 0};
    std::vector<f32> out(4096);
    const u32 preview = engine.motion_sculpt(*shape, flat.data(), static_cast<u32>(s.size()), o, Engine::kMotionSculptOptions,
                                             out.data(), static_cast<u32>(out.size()));
    AUREA_CHECK(preview > 2);
    AUREA_CHECK(l->tracks.find(TrackProperty::PositionX) == nullptr);   // preview writes nothing
    AUREA_CHECK_NEAR(out[2], 400.0f, 0.01f);                            // the path starts at the layer
    o[7] = 1;   // apply
    AUREA_CHECK(engine.motion_sculpt(*shape, flat.data(), static_cast<u32>(s.size()), o, Engine::kMotionSculptOptions,
                                     out.data(), static_cast<u32>(out.size())) > 0);
    const Track* tx = l->tracks.find(TrackProperty::PositionX);
    AUREA_CHECK(tx != nullptr); if (!tx) return;
    std::printf("[%zu keys] ", tx->keys.size());
    AUREA_CHECK(tx->keys.size() >= 2 && tx->keys.size() <= 12);
    AUREA_CHECK_EQ(tx->keys.front().time.value, 0ll);
    AUREA_CHECK_EQ(tx->keys.back().time.value, 30ll);
    AUREA_CHECK_NEAR(tx->keys.back().value, 1200.0f, 0.5f);
    AUREA_CHECK(!l->positionTangents.empty());   // a curved path, not straight segments
    const f32 midX = tx->value_or_f(15.0, 0.0f);

    // Partial re-record of frames 10..20 with a different gesture: frames 0..9
    // and 21..30 keep their keys and frame 20 still meets the old path.
    Vec3 before20{};
    {
        const Track* ty = l->tracks.find(TrackProperty::PositionY);
        before20 = {tx->value_or_f(20.0, 0), ty->value_or_f(20.0, 0), 0};
        if (Vec3 sp; spatial_position(l->tracks, l->positionTangents, l->transform.position, 20.0, sp)) before20 = sp;
    }
    const auto again = msc::gesture(10.0 / 30.0, 120.0, [](f64 t) { return Vec2{0.0f, static_cast<f32>(-900 * t)}; });
    std::vector<f64> flat2;
    for (const auto& v : again) { flat2.push_back(v.t); flat2.push_back(v.x); flat2.push_back(v.y); }
    f64 o2[Engine::kMotionSculptOptions] = {10, 10, 0.2, 1.0, 0, 0.5, 0, 1, 1, 0};
    AUREA_CHECK(engine.motion_sculpt(*shape, flat2.data(), static_cast<u32>(again.size()), o2, Engine::kMotionSculptOptions,
                                     nullptr, 0) > 0);
    tx = l->tracks.find(TrackProperty::PositionX);
    const Track* ty = l->tracks.find(TrackProperty::PositionY);
    Vec3 after20{tx->value_or_f(20.0, 0), ty->value_or_f(20.0, 0), 0};
    if (Vec3 sp; spatial_position(l->tracks, l->positionTangents, l->transform.position, 20.0, sp)) after20 = sp;
    AUREA_CHECK_NEAR(after20.x, before20.x, 0.5f);
    AUREA_CHECK_NEAR(after20.y, before20.y, 0.5f);
    AUREA_CHECK_EQ(tx->keys.back().time.value, 30ll);
    f32 lowest = 1e9f;
    for (f64 f = 10; f <= 20; f += 1) lowest = std::min(lowest, ty->value_or_f(f, 0));
    AUREA_CHECK(lowest < 560.0f);   // the new gesture went up (the old path stays below 670 there)

    // Undo twice: back to the layer with no animation.
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(engine.apply_command(undo).ok());
    AUREA_CHECK(engine.apply_command(undo).ok());
    l = comp->layer(LayerId::unpack(*shape));
    AUREA_CHECK(l != nullptr);
    if (l) {
        const Track* back = l->tracks.find(TrackProperty::PositionX);
        AUREA_CHECK(back == nullptr || back->keys.empty());
        AUREA_CHECK_NEAR(l->transform.position.x, 400.0f, 0.01f);
    }
    (void)midX;
    engine.shutdown();
}

// The applied recording stays on the layer and in the project file: reopening
// the panel adjusts the same gesture again, and re-applying the whole take
// brings back the part re-recorded over it.
AUREA_TEST(MotionSculptEngine, RecordingIsSavedWithTheProjectAndReappliesWithItsParts) {
    Engine engine; AUREA_CHECK(engine.initialize(headless_config()).ok());
    AUREA_CHECK(engine.new_project(1920, 1080, 30., "motion sculpt saved").ok());
    auto shape = engine.add_shape(0);
    AUREA_CHECK(shape.ok()); if (!shape.ok()) return;
    auto layer = [&]() {
        auto* comp = engine.project()->timeline().composition(engine.project()->timeline().current());
        return comp ? comp->layer(LayerId::unpack(*shape)) : nullptr;
    };
    layer()->transform.position = {400, 500, 0};
    // The layer starts at frame 5 of the composition: the take keeps its local frame.
    layer()->start = FrameIndex{5};
    const auto s = msc::gesture(1.0, 120.0, [](f64 t) {
        return Vec2{static_cast<f32>(1000 + 800 * t), static_cast<f32>(300 + 200 * std::sin(t * kPi))};
    });
    std::vector<f64> flat;
    for (const auto& v : s) { flat.push_back(v.t); flat.push_back(v.x); flat.push_back(v.y); }
    f64 o[Engine::kMotionSculptOptions] = {5, 30, 0.3, 1.0, 0, 0.5, 0, 1, 0, 1, 0, 1.0};
    AUREA_CHECK(engine.motion_sculpt(*shape, flat.data(), static_cast<u32>(s.size()), o, Engine::kMotionSculptOptions,
                                     nullptr, 0) > 0);
    const auto again = msc::gesture(10.0 / 30.0, 120.0, [](f64 t) { return Vec2{0.0f, static_cast<f32>(-900 * t)}; });
    std::vector<f64> flat2;
    for (const auto& v : again) { flat2.push_back(v.t); flat2.push_back(v.x); flat2.push_back(v.y); }
    f64 o2[Engine::kMotionSculptOptions] = {15, 10, 0.2, 1.0, 0, 0.5, 0, 1, 1, 0, 0, 0};
    AUREA_CHECK(engine.motion_sculpt(*shape, flat2.data(), static_cast<u32>(again.size()), o2, Engine::kMotionSculptOptions,
                                     nullptr, 0) > 0);
    AUREA_CHECK(layer()->sculptTakes && layer()->sculptTakes->size() == 2u);
    auto y15 = [&]() {
        const Layer* l = layer();
        const Track* tx = l->tracks.find(TrackProperty::PositionX);
        const Track* ty = l->tracks.find(TrackProperty::PositionY);
        Vec3 p{tx->value_or_f(15.0, 0), ty->value_or_f(15.0, 0), 0};
        if (Vec3 sp; spatial_position(l->tracks, l->positionTangents, l->transform.position, 15.0, sp)) p = sp;
        return p.y;
    };
    const f32 partY = y15();

    const auto directory = std::filesystem::temp_directory_path() /
        ("aurea_sculpt_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    const auto file = (directory / "sculpt.aurea").string();
    AUREA_CHECK(engine.save_project(file.c_str()).ok());
    AUREA_CHECK(engine.load_project(file.c_str()).ok());
    AUREA_CHECK(layer() != nullptr); if (!layer()) return;

    f64 saved[Engine::kMotionSculptOptions] = {};
    u32 parts = 0;
    const u32 n = engine.motion_sculpt_take(*shape, saved, Engine::kMotionSculptOptions, nullptr, 0, &parts);
    AUREA_CHECK_EQ(n, static_cast<u32>(flat.size()));
    AUREA_CHECK_EQ(parts, 1u);
    AUREA_CHECK_NEAR(saved[0], 5.0, 1e-9);     // back in composition frames
    AUREA_CHECK_NEAR(saved[2], 0.3, 1e-9);
    AUREA_CHECK_NEAR(saved[9], 1.0, 1e-9);     // duration by the gesture (the panel's)
    std::vector<f64> back(n);
    AUREA_CHECK_EQ(engine.motion_sculpt_take(*shape, saved, Engine::kMotionSculptOptions, back.data(), n), n);
    AUREA_CHECK(back == flat);

    // Adjust the whole take again (same settings, keep the parts): the part is still there.
    saved[10] = 1;
    AUREA_CHECK(engine.motion_sculpt(*shape, back.data(), n / 3, saved, Engine::kMotionSculptOptions, nullptr, 0) > 0);
    AUREA_CHECK_NEAR(y15(), partY, 0.5f);
    AUREA_CHECK(layer()->sculptTakes && layer()->sculptTakes->size() == 2u);
    // A new whole recording drops the parts.
    saved[10] = 0;
    AUREA_CHECK(engine.motion_sculpt(*shape, back.data(), n / 3, saved, Engine::kMotionSculptOptions, nullptr, 0) > 0);
    AUREA_CHECK(layer()->sculptTakes && layer()->sculptTakes->size() == 1u);
    AUREA_CHECK(std::fabs(y15() - partY) > 20.0f);
    // Undo brings the parts back with the keys.
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(engine.apply_command(undo).ok());
    AUREA_CHECK(layer()->sculptTakes && layer()->sculptTakes->size() == 2u);
    AUREA_CHECK_NEAR(y15(), partY, 0.5f);
    // Position keys deleted by hand: nothing left to reopen.
    layer()->tracks.find(TrackProperty::PositionX)->keys.clear();
    AUREA_CHECK_EQ(engine.motion_sculpt_take(*shape, saved, Engine::kMotionSculptOptions, nullptr, 0), 0u);
    engine.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
}

// Follow the path, soft: a corner turns over several frames, a pause never
// turns, a full loop keeps counting (no 359° → 0° flip) and kinks do not snap.
AUREA_TEST(MotionSculpt, FollowTurnIsSoftHoldsOnPausesAndUnwraps) {
    std::vector<Vec2> path;
    for (int f = 0; f < 30; ++f) path.push_back({static_cast<f32>(f * 10), 0.0f});        // right
    for (int f = 0; f < 20; ++f) path.push_back(path.back());                              // pause
    const Vec2 corner = path.back();
    for (int f = 1; f <= 30; ++f)                                                           // down, shaky
        path.push_back({corner.x + ((f % 2) ? 2.0f : -2.0f), corner.y + static_cast<f32>(f * 10)});
    const auto turn = sculpt::follow_turn(path, 30.0, 0.5f, 1.0f);
    AUREA_CHECK_EQ(turn.size(), path.size());
    AUREA_CHECK_NEAR(turn.front(), 0.0f, 1e-4f);
    AUREA_CHECK_NEAR(turn.back(), 90.0f, 4.0f);
    f32 step = 0.0f;
    for (usize f = 1; f < turn.size(); ++f) step = std::max(step, std::fabs(turn[f] - turn[f - 1]));
    std::printf("[max %.2f deg/frame] ", step);
    AUREA_CHECK(step < 8.0f);                       // a hard snap would be 90° in one frame
    // The pause (frames 30..49): the layer does not turn while it stands still,
    // not even just before it moves again.
    for (usize f = 31; f < 49; ++f) AUREA_CHECK_NEAR(turn[f], turn[30], 1e-4f);

    // A full circle, clockwise on screen: the turn keeps growing to ~360°.
    std::vector<Vec2> loop;
    for (int f = 0; f <= 120; ++f) {
        const f64 a = 2.0 * kPi * f / 120.0;
        loop.push_back({static_cast<f32>(300 * std::cos(a)), static_cast<f32>(300 * std::sin(a))});
    }
    const auto spin = sculpt::follow_turn(loop, 30.0, 0.5f, 1.0f);
    for (usize f = 1; f < spin.size(); ++f) AUREA_CHECK(spin[f] >= spin[f - 1] - 0.5f);
    AUREA_CHECK(spin.back() > 300.0f);

    // Few keys for the curve: 1D fit within the tolerance.
    const auto keys = sculpt::fit_curve(spin, 0.4f);
    AUREA_CHECK(keys.size() >= 2 && keys.size() < spin.size() / 2);
}

AUREA_TEST(MotionSculptEngine, FollowWritesSoftRotationKeysNotAutoOrient) {
    Engine engine; AUREA_CHECK(engine.initialize(headless_config()).ok());
    AUREA_CHECK(engine.new_project(1920, 1080, 30., "motion sculpt follow").ok());
    auto shape = engine.add_shape(0);
    AUREA_CHECK(shape.ok()); if (!shape.ok()) return;
    auto* comp = engine.project()->timeline().composition(engine.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*shape));
    l->transform.position = {400, 500, 0};
    l->transform.rotation.z = 15.0f;
    l->autoOrient = 1;
    // Right, then a sharp turn down.
    const auto s = msc::gesture(1.0, 120.0, [](f64 t) {
        return t < 0.5 ? Vec2{static_cast<f32>(1600 * t), 0.0f} : Vec2{800.0f, static_cast<f32>(1600 * (t - 0.5))};
    });
    std::vector<f64> flat;
    for (const auto& v : s) { flat.push_back(v.t); flat.push_back(v.x); flat.push_back(v.y); }
    f64 o[Engine::kMotionSculptOptions] = {0, 30, 0.5, 1.0, 0, 0.5, 1, 1, 0, 0, 0, 1.0};
    AUREA_CHECK(engine.motion_sculpt(*shape, flat.data(), static_cast<u32>(s.size()), o, Engine::kMotionSculptOptions,
                                     nullptr, 0) > 0);
    l = comp->layer(LayerId::unpack(*shape));
    AUREA_CHECK_EQ(static_cast<int>(l->autoOrient), 0);
    const Track* rz = l->tracks.find(TrackProperty::RotationZ);
    AUREA_CHECK(rz != nullptr && rz->keys.size() >= 2); if (!rz) return;
    AUREA_CHECK_NEAR(rz->value_or_f(0.0, 0.0f), 15.0f, 0.5f);      // starts where the layer faces
    AUREA_CHECK_NEAR(rz->value_or_f(30.0, 0.0f), 105.0f, 6.0f);    // ends turned down (+90°)
    f32 step = 0.0f;
    for (f64 f = 1; f <= 30; f += 1) step = std::max(step, std::fabs(rz->value_or_f(f, 0) - rz->value_or_f(f - 1, 0)));
    std::printf("[max %.2f deg/frame, %zu keys] ", step, rz->keys.size());
    AUREA_CHECK(step < 15.0f);
    // Following switched off on the saved recording: the turn goes away.
    o[6] = 0;
    AUREA_CHECK(engine.motion_sculpt(*shape, flat.data(), static_cast<u32>(s.size()), o, Engine::kMotionSculptOptions,
                                     nullptr, 0) > 0);
    l = comp->layer(LayerId::unpack(*shape));
    rz = l->tracks.find(TrackProperty::RotationZ);
    AUREA_CHECK(rz == nullptr || rz->keys.empty());
    engine.shutdown();
}

AUREA_TEST(CameraSculpt, EtchesAnEditableOrbitWithTheCapturedTiming) {
    Engine engine;
    AUREA_CHECK(engine.initialize(headless_config()).ok());
    AUREA_CHECK(engine.new_project(1000, 1000, 30, "3D Sculpting").ok());
    const auto id = engine.add_camera();
    AUREA_CHECK(id.ok()); if (!id.ok()) return;
    auto* comp = engine.project()->timeline().composition(engine.project()->timeline().current());
    const auto cameraId = LayerId::unpack(*id);
    Layer* camera = comp->layer(cameraId);
    camera->transform.position = Vec3{500, 500, -800};
    camera->transform.rotation = Vec3{};
    camera->camera.twoNode = false;
    camera->camera.focusDistance = 800;
    const auto s = msc::gesture(1.0, 120.0, [](f64 t) {
        return Vec2{static_cast<f32>(230 + 440 * t * t), static_cast<f32>(325 + 200 * t * t)};
    });
    std::vector<f64> samples;
    for (const auto& p : s) samples.insert(samples.end(), {p.t, p.x, p.y});
    f64 o[Engine::kMotionSculptOptions] = {0, 30, 0, 1, 0, 0.7, 0.5, 0};
    std::vector<f32> overlay(1024);
    AUREA_CHECK(engine.motion_sculpt(*id, samples.data(), static_cast<u32>(s.size()), o, Engine::kMotionSculptOptions,
                                    overlay.data(), static_cast<u32>(overlay.size())) > 2);
    AUREA_CHECK(camera->tracks.find(TrackProperty::PositionX) == nullptr);
    AUREA_CHECK_NEAR(overlay[2], 230.0f, 0.001f);
    AUREA_CHECK_NEAR(overlay[3], 325.0f, 0.001f);
    o[7] = 1;
    AUREA_CHECK(engine.motion_sculpt(*id, samples.data(), static_cast<u32>(s.size()), o, Engine::kMotionSculptOptions,
                                    nullptr, 0) > 2);
    const Track* z = camera->tracks.find(TrackProperty::PositionZ);
    AUREA_CHECK(z && z->keys.size() < 31);
    auto pose = [&](f64 t) { return world::world_3d_frac(*comp, *camera, t); };
    auto xyz = [](Vec4 v) { return Vec3{v.x, v.y, v.z}; };
    const Vec3 start = xyz(pose(0).col[3]), mid = xyz(pose(15).col[3]), end = xyz(pose(30).col[3]);
    AUREA_CHECK_NEAR(start.z, -800.0f, 0.001f);
    AUREA_CHECK(end.x > start.x + 400.0f && end.y > start.y + 100.0f && end.z > start.z + 150.0f);
    AUREA_CHECK((end - mid).length() > (mid - start).length() * 2.0f);
    for (f64 frame : {0.0, 4.5, 15.0, 29.5, 30.0}) {
        const Mat4 m = pose(frame);
        const Vec3 delta = Vec3{500, 500, 0} - xyz(m.col[3]);
        AUREA_CHECK_NEAR(delta.length(), 800.0f, 2.0f);
        AUREA_CHECK(xyz(m.col[2]).normalized().dot(delta.normalized()) > 0.999f);
    }
    o[4] = 1; // Constant speed measures travel on the 3D orbit.
    AUREA_CHECK(engine.motion_sculpt(*id, samples.data(), static_cast<u32>(s.size()), o, Engine::kMotionSculptOptions,
                                    nullptr, 0) > 2);
    const f32 early = (xyz(pose(5).col[3]) - xyz(pose(0).col[3])).length();
    const f32 late = (xyz(pose(30).col[3]) - xyz(pose(25).col[3])).length();
    AUREA_CHECK_NEAR(early, late, 3.0f);
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(engine.apply_command(undo).ok());
    AUREA_CHECK(engine.apply_command(undo).ok());
    camera = comp->layer(cameraId);
    AUREA_CHECK(camera && camera->tracks.find(TrackProperty::PositionZ) == nullptr);
    engine.shutdown();
}

AUREA_TEST(CameraSculpt, SceneGestureProjectsAndBakesTheSameOrbit) {
    Engine engine;
    AUREA_CHECK(engine.initialize(headless_config()).ok());
    AUREA_CHECK(engine.new_project(1000, 1000, 30, "Scene 3D Sculpting").ok());
    const auto id = engine.add_camera();
    AUREA_CHECK(id.ok()); if (!id.ok()) return;
    auto* comp = engine.project()->timeline().composition(engine.project()->timeline().current());
    Layer* camera = comp->layer(LayerId::unpack(*id));
    camera->transform.position = Vec3{500, 500, -800};
    camera->transform.rotation = Vec3{};
    camera->camera.twoNode = false;
    camera->camera.focusDistance = 800;
    f64 angle[2]{};
    AUREA_CHECK(!engine.camera_sculpt_sample(*id, 0, 500, 500, angle));

    const SceneEditorView view{true, -30, 20, 3};
    engine.set_scene_editor(true, view.yaw, view.pitch, view.distance);
    const Mat4 projection = scene_editor_projection(1000, 1000, view);
    const auto screen = [](const Mat4& vp, Vec3 point) {
        const Vec4 p = vp * Vec4{point, 1};
        return Vec2{p.x / p.w, p.y / p.w};
    };
    const Vec3 initial{500, 500, -800};
    const Vec3 goal{500 + 800 * std::sin(0.35f), 500, -800 * std::cos(0.35f)};
    const Vec2 a = screen(projection, initial), b = screen(projection, goal);
    f64 samples[6]{0, 0, 0, 1, 0, 0};
    AUREA_CHECK(engine.camera_sculpt_sample(*id, 0, a.x, a.y, samples + 1));
    AUREA_CHECK(engine.camera_sculpt_sample(*id, 0, b.x, b.y, samples + 4));

    f32 overlay[405]{};
    AUREA_CHECK_EQ(engine.camera_sculpt_overlay(*id, 0, 30, samples, 2, 0.5f, 1, false, overlay, 405), 9u);
    AUREA_CHECK_NEAR(overlay[5], a.x, 0.2f);
    AUREA_CHECK_NEAR(overlay[6], a.y, 0.2f);
    AUREA_CHECK_NEAR(overlay[1], b.x, 0.2f);
    AUREA_CHECK_NEAR(overlay[2], b.y, 0.2f);
    AUREA_CHECK(camera->tracks.find(TrackProperty::PositionX) == nullptr);

    f64 options[Engine::kMotionSculptOptions]{0, 30, 0, 1, 0, 0.8, 0.5, 1, 0, 1, 0, 1, 1};
    AUREA_CHECK(engine.motion_sculpt(*id, samples, 2, options, Engine::kMotionSculptOptions, nullptr, 0) > 0);
    const Mat4 end = world::world_3d_frac(*comp, *camera, 30);
    AUREA_CHECK_NEAR(end.col[3].x, goal.x, 0.5f);
    AUREA_CHECK_NEAR(end.col[3].y, goal.y, 0.5f);
    AUREA_CHECK_NEAR(end.col[3].z, goal.z, 0.5f);
    const SceneEditorView other{true, 30, -10, 4};
    engine.set_scene_editor(true, other.yaw, other.pitch, other.distance);
    const u32 written = engine.camera_sculpt_overlay(*id, 0, 30, nullptr, 0, 0.5f, 1, true, overlay, 405);
    AUREA_CHECK_EQ(written, 67u);
    const Vec2 projected = screen(scene_editor_projection(1000, 1000, other), goal);
    AUREA_CHECK_NEAR(overlay[65], projected.x, 0.2f);
    AUREA_CHECK_NEAR(overlay[66], projected.y, 0.2f);
    f64 saved[Engine::kMotionSculptOptions]{};
    AUREA_CHECK_EQ(engine.motion_sculpt_take(*id, saved, Engine::kMotionSculptOptions, nullptr, 0), 6u);
    AUREA_CHECK_EQ(saved[12], 1.0);
    engine.shutdown();
}

AUREA_TEST(CameraSculpt, ObjectLockAimsAtAnAnimatedTargetAndSurvivesReload) {
    Engine engine;
    AUREA_CHECK(engine.initialize(headless_config()).ok());
    AUREA_CHECK(engine.new_project(1000, 1000, 30, "Camera lock").ok());
    const auto camera = engine.add_camera();
    const auto target = engine.add_shape(0);
    const auto child = engine.add_shape(0);
    AUREA_CHECK(camera.ok() && target.ok() && child.ok());
    if (!camera.ok() || !target.ok() || !child.ok()) return;
    auto* comp = engine.project()->timeline().composition(engine.project()->timeline().current());
    const LayerId cameraId = LayerId::unpack(*camera), targetId = LayerId::unpack(*target), childId = LayerId::unpack(*child);
    Layer* eye = comp->layer(cameraId);
    Layer* object = comp->layer(targetId);
    eye->transform.position = Vec3{500, 500, -800};
    object->threeD = true;
    object->transform.anchor = Vec3{60, 45, 10};
    object->transform.position = Vec3{500, 610, 80};
    auto& x = object->tracks.get_or_create(TrackProperty::PositionX);
    (void)x.set(FrameIndex{0}, 500, Interpolation::Linear);
    (void)x.set(FrameIndex{30}, 850, Interpolation::Linear);
    comp->layer(childId)->threeD = true;
    comp->layer(childId)->parent = cameraId;
    AUREA_CHECK(!engine.set_camera_target(*camera, *camera));
    AUREA_CHECK(!engine.set_camera_target(*camera, *child));
    AUREA_CHECK(engine.set_camera_target(*camera, *target));
    AUREA_CHECK_EQ(engine.camera_target(*camera), *target);
    const auto s = msc::gesture(1.0, 120.0, [](f64 t) {
        return Vec2{static_cast<f32>(200 + 300 * t), static_cast<f32>(100 + 120 * t)};
    });
    std::vector<f64> samples;
    for (const auto& p : s) samples.insert(samples.end(), {p.t, p.x, p.y});
    f64 o[Engine::kMotionSculptOptions] = {0, 30, 0, 1, 0, 0.7, 0.5, 1};
    AUREA_CHECK(engine.motion_sculpt(*camera, samples.data(), static_cast<u32>(s.size()), o,
                                    Engine::kMotionSculptOptions, nullptr, 0) > 2);
    auto aimed = [&]() {
        for (f64 frame : {0.0, 7.5, 30.0}) {
            const Mat4 m = world::world_3d_frac(*comp, *eye, frame);
            const Vec3 origin{m.col[3].x, m.col[3].y, m.col[3].z};
            const Vec3 look = Vec3{m.col[2].x, m.col[2].y, m.col[2].z}.normalized();
            const Vec3 expected = (world::layer_anchor_world_3d(*comp, *object, frame) - origin).normalized();
            if (look.dot(expected) < 0.99999f) return false;
        }
        return true;
    };
    AUREA_CHECK(aimed());
    const auto file = std::filesystem::temp_directory_path() /
        ("aurea_camera_sculpt_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".aurea");
    AUREA_CHECK(engine.save_project(file.string().c_str()).ok());
    AUREA_CHECK(engine.load_project(file.string().c_str()).ok());
    comp = engine.project()->timeline().composition(engine.project()->timeline().current());
    eye = comp->layer(cameraId);
    object = comp->layer(targetId);
    AUREA_CHECK(eye && object);
    if (eye && object) {
        AUREA_CHECK_EQ(engine.camera_target(*camera), *target);
        AUREA_CHECK(aimed());
        f64 saved[Engine::kMotionSculptOptions]{};
        AUREA_CHECK_EQ(engine.motion_sculpt_take(*camera, saved, Engine::kMotionSculptOptions, nullptr, 0),
                       static_cast<u32>(samples.size()));
        AUREA_CHECK_NEAR(saved[6], 0.5, 0.001);
        AUREA_CHECK(engine.set_camera_target(*camera, 0));
        AUREA_CHECK_EQ(engine.camera_target(*camera), 0u);
        AUREA_CHECK(!aimed());
        Command undo; undo.type = CommandType::Undo;
        AUREA_CHECK(engine.apply_command(undo).ok());
        AUREA_CHECK_EQ(engine.camera_target(*camera), *target);
        comp->retime(60);
        AUREA_CHECK_EQ(engine.motion_sculpt_take(*camera, saved, Engine::kMotionSculptOptions, nullptr, 0),
                       static_cast<u32>(samples.size()));
        AUREA_CHECK_NEAR(saved[1], 60.0, 0.001);
        AUREA_CHECK(comp->remove_layer(targetId));
        AUREA_CHECK_EQ(engine.camera_target(*camera), 0u);
    }
    engine.shutdown();
    std::error_code ec;
    std::filesystem::remove(file, ec);
}
