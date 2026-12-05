// =============================================================================
//  Rastreio de câmera 3D: solver com câmera conhecida (FOV, trajetória,
//  rotação) e o pipeline de imagem (pontos → Lucas-Kanade → solve).
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/tracking/CameraTracker.hpp"
#include "aurea/tracking/CameraTrackData.hpp"
#include "aurea/project/Serialization.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace aurea;
using namespace aurea::tracking;

namespace {

constexpr f64 kPiT = 3.14159265358979323846;

struct TruthCam {
    f64 R[9];   // mundo → câmera
    f64 C[3];   // centro
};

/// R = Rz·Ry·Rx (câmera → mundo) e a câmera do quadro i: travelling em X,
/// subida leve em Y, avanço em Z e giro em Y (panorâmica) e X.
TruthCam truth_camera(u32 i, u32 n) {
    const f64 u = static_cast<f64>(i) / static_cast<f64>(n - 1);
    const f64 ry = (-8.0 + 16.0 * u) * kPiT / 180.0, rx = (3.0 * std::sin(u * kPiT)) * kPiT / 180.0, rz = 1.5 * u * kPiT / 180.0;
    const f64 cx = std::cos(rx), sx = std::sin(rx), cy = std::cos(ry), sy = std::sin(ry), cz = std::cos(rz), sz = std::sin(rz);
    // Rwc = Rz·Ry·Rx
    const f64 Rx[9] = {1, 0, 0, 0, cx, -sx, 0, sx, cx};
    const f64 Ry[9] = {cy, 0, sy, 0, 1, 0, -sy, 0, cy};
    const f64 Rz[9] = {cz, -sz, 0, sz, cz, 0, 0, 0, 1};
    f64 T[9], Rwc[9];
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) { T[r * 3 + c] = 0; for (int k = 0; k < 3; ++k) T[r * 3 + c] += Ry[r * 3 + k] * Rx[k * 3 + c]; }
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) { Rwc[r * 3 + c] = 0; for (int k = 0; k < 3; ++k) Rwc[r * 3 + c] += Rz[r * 3 + k] * T[k * 3 + c]; }
    TruthCam t{};
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) t.R[r * 3 + c] = Rwc[c * 3 + r];   // mundo → câmera = transposta
    t.C[0] = -1.2 + 2.4 * u;
    t.C[1] = -0.3 * u;
    t.C[2] = 0.8 * u;
    return t;
}

bool project_truth(const TruthCam& c, const f64 X[3], f64 f, f64 cx, f64 cy, f64& u, f64& v) {
    const f64 d[3] = {X[0] - c.C[0], X[1] - c.C[1], X[2] - c.C[2]};
    const f64 x = c.R[0] * d[0] + c.R[1] * d[1] + c.R[2] * d[2];
    const f64 y = c.R[3] * d[0] + c.R[4] * d[1] + c.R[5] * d[2];
    const f64 z = c.R[6] * d[0] + c.R[7] * d[1] + c.R[8] * d[2];
    if (z < 0.5) return false;
    u = f * x / z + cx;
    v = f * y / z + cy;
    return true;
}

struct Scene {
    std::vector<std::array<f64, 3>> pts;
};

Scene make_scene(u32 count) {
    Scene s;
    std::mt19937 rng(42u);
    std::uniform_real_distribution<f64> ux(-5.0, 5.0), uy(-3.0, 3.0), uz(5.0, 12.0);
    for (u32 i = 0; i < count; ++i) s.pts.push_back({ux(rng), uy(rng), uz(rng)});
    return s;
}

/// Compara a solução com a verdade no referencial da câmera 0 (centros
/// normalizados pela distância até a última câmera). Erros: posição (fração
/// do caminho) e rotação (graus), os piores do vídeo.
void compare(const CameraSolution& s, u32 n, f64& posErr, f64& rotErr) {
    const TruthCam c0 = truth_camera(0, n), cl = truth_camera(n - 1, n);
    auto rel = [&](const TruthCam& c, f64 out[3]) {
        const f64 d[3] = {c.C[0] - c0.C[0], c.C[1] - c0.C[1], c.C[2] - c0.C[2]};
        for (int r = 0; r < 3; ++r) out[r] = c0.R[r * 3] * d[0] + c0.R[r * 3 + 1] * d[1] + c0.R[r * 3 + 2] * d[2];
    };
    f64 last[3];
    rel(cl, last);
    const f64 tl = std::sqrt(last[0] * last[0] + last[1] * last[1] + last[2] * last[2]);
    const Vec3 el = s.poses[n - 1].center();
    const f64 sl = std::sqrt(static_cast<f64>(el.x) * el.x + static_cast<f64>(el.y) * el.y + static_cast<f64>(el.z) * el.z);
    posErr = 0;
    rotErr = 0;
    for (u32 i = 0; i < n; ++i) {
        if (!s.poses[i].valid) { posErr = 1e9; return; }
        const TruthCam ci = truth_camera(i, n);
        f64 t[3];
        rel(ci, t);
        const Vec3 e = s.poses[i].center();
        const f64 dx = t[0] / tl - e.x / sl, dy = t[1] / tl - e.y / sl, dz = t[2] / tl - e.z / sl;
        posErr = std::max(posErr, std::sqrt(dx * dx + dy * dy + dz * dz));
        // Rotação relativa verdadeira: Ri·R0ᵀ; estimada: Ri (a câmera 0 é a identidade).
        f64 Rt[9];
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) { Rt[r * 3 + c] = 0; for (int k = 0; k < 3; ++k) Rt[r * 3 + c] += ci.R[r * 3 + k] * c0.R[c * 3 + k]; }
        // ângulo de Rtᵀ·Re: traço
        f64 tr = 0;
        for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) tr += Rt[k * 3 + r] * s.poses[i].R[k * 3 + r];
        rotErr = std::max(rotErr, std::acos(std::clamp((tr - 1.0) * 0.5, -1.0, 1.0)) * 180.0 / kPiT);
    }
}

} // namespace

AUREA_TEST(Tracking, SolverRecoversKnownCameraFovAndPath) {
    const u32 W = 640, H = 360, N = 90;
    const f64 fovTrue = 55.0;
    const f64 f = 0.5 * H / std::tan(0.5 * fovTrue * kPiT / 180.0);
    const Scene sc = make_scene(260);
    Tracks2D T;
    T.frames = N;
    T.width = W;
    T.height = H;
    std::mt19937 rng(5u);
    std::normal_distribution<f64> noise(0.0, 0.3);
    for (const auto& X : sc.pts) {
        std::vector<Vec2> row(N, Vec2{NAN, NAN});
        u32 seen = 0;
        for (u32 i = 0; i < N; ++i) {
            f64 u, v;
            if (project_truth(truth_camera(i, N), X.data(), f, W * 0.5, H * 0.5, u, v) && u > 8 && v > 8 && u < W - 8 && v < H - 8) {
                row[i] = Vec2{static_cast<f32>(u + noise(rng)), static_cast<f32>(v + noise(rng))};
                ++seen;
            }
        }
        if (seen >= 2) T.pos.push_back(std::move(row));
    }
    SolveOptions opt;
    const CameraSolution s = solve_camera(T, opt);
    f64 posErr = 0, rotErr = 0;
    if (s.ok) compare(s, N, posErr, rotErr);
    std::printf("    camera: %s; FOV %.1f (verdade %.1f); erro %.3f px; %u rastros, %u pontos, %u/%u quadros; posicao %.2f%% do caminho; rotacao %.2f graus; confianca %.2f %s\n",
                s.ok ? "resolvida" : "falhou", s.fovY * 180.0 / kPiT, fovTrue, s.rmsError, s.tracks, s.inliers, s.framesSolved, N,
                posErr * 100.0, rotErr, s.confidence, s.failure.c_str());
    AUREA_CHECK(s.ok);
    AUREA_CHECK(!s.rotationOnly);
    AUREA_CHECK(std::fabs(s.fovY * 180.0 / kPiT - fovTrue) < 5.0);
    AUREA_CHECK(s.rmsError < 0.8f);
    AUREA_CHECK(s.framesSolved == N);
    AUREA_CHECK(posErr < 0.03);
    AUREA_CHECK(rotErr < 0.5);
}

AUREA_TEST(Tracking, TripodShotIsSolvedAsRotationOnly) {
    // Só panorâmica (centro parado): sem paralaxe, o solve diz "só rotação".
    const u32 W = 640, H = 360, N = 60;
    const f64 f = 0.5 * H / std::tan(0.5 * 50.0 * kPiT / 180.0);
    const Scene sc = make_scene(220);
    Tracks2D T;
    T.frames = N;
    T.width = W;
    T.height = H;
    for (const auto& X : sc.pts) {
        std::vector<Vec2> row(N, Vec2{NAN, NAN});
        u32 seen = 0;
        for (u32 i = 0; i < N; ++i) {
            TruthCam c = truth_camera(i, N);
            c.C[0] = c.C[1] = c.C[2] = 0.0;
            f64 u, v;
            if (project_truth(c, X.data(), f, W * 0.5, H * 0.5, u, v) && u > 8 && v > 8 && u < W - 8 && v < H - 8) {
                row[i] = Vec2{static_cast<f32>(u), static_cast<f32>(v)};
                ++seen;
            }
        }
        if (seen >= 2) T.pos.push_back(std::move(row));
    }
    const usize backgroundTracks = T.pos.size();
    // Moving foreground points are present but do not follow camera rotation.
    std::mt19937 foregroundRng(927u);
    std::uniform_real_distribution<f32> fx(30, W - 30), fy(30, H - 30);
    for (u32 i = 0; i < 20; ++i) {
        std::vector<Vec2> row(N);
        for (Vec2& p : row) p = Vec2{fx(foregroundRng), fy(foregroundRng)};
        T.pos.push_back(std::move(row));
    }
    const CameraSolution s = solve_camera(T, SolveOptions{});
    std::printf("    tripe: %s, so rotacao %d, FOV %.1f (verdade 50), erro %.3f px\n", s.ok ? "resolvida" : "falhou", s.rotationOnly ? 1 : 0,
                s.fovY * 180.0 / kPiT, s.rmsError);
    AUREA_CHECK(s.ok && s.rotationOnly);
    AUREA_CHECK(s.rmsError < 0.5f);
    AUREA_CHECK_EQ(s.trackSolved.size(), T.pos.size());
    if (s.trackSolved.size() == T.pos.size()) {
        u32 solvedBackground = 0;
        for (usize i = 0; i < backgroundTracks; ++i) solvedBackground += s.trackSolved[i];
        AUREA_CHECK(solvedBackground * 10 > backgroundTracks * 9);
        for (usize i = backgroundTracks; i < T.pos.size(); ++i) AUREA_CHECK_EQ(s.trackSolved[i], 0u);
        AUREA_CHECK_EQ(s.inliers, solvedBackground);
    }
}

AUREA_TEST(Tracking, DominantFloorRefitsConsensusAndRejectsDegenerateGeometry) {
    std::vector<Vec3> points;
    for (int z = 0; z < 20; ++z) for (int x = 0; x < 20; ++x) {
        const f32 px = (x - 9.5f) * 0.4f, pz = (z - 9.5f) * 0.4f;
        points.push_back(Vec3{px, 2.0f + 0.25f * px - 0.17f * pz + 0.04f * std::sin(1.37f * x + 2.31f * z), pz});
    }
    for (int i = 0; i < 100; ++i) points.push_back(Vec3{(i % 10 - 5) * 0.7f, 5.f + (i % 7) * 0.3f, (i / 10 - 5) * 0.7f});
    Vec3 center{}, normal{};
    AUREA_CHECK(dominant_plane(points, 0.12f, 0.7f, center, normal));
    Vec3 expected{-0.25f, 1.f, 0.17f};
    expected = expected * (1.f / expected.length());
    if (normal.dot(expected) < 0) normal = normal * -1.f;
    AUREA_CHECK((normal - expected).length() < 0.001f);
    AUREA_CHECK(std::fabs(center.y - 2.f) < 0.005f);
    points.clear();
    for (int i = 0; i < 40; ++i) points.push_back(Vec3{static_cast<f32>(i), 2.f, 3.f});
    AUREA_CHECK(!dominant_plane(points, 0.1f, 0.7f, center, normal));
}

AUREA_TEST(Tracking, InvalidTracksAndCancelledSolveDoNotEnterNumericalSolver) {
    AUREA_CHECK(!Tracks2D::present(Vec2{12.f, NAN}));
    AUREA_CHECK(!Tracks2D::present(Vec2{INFINITY, 12.f}));
    Tracks2D tracks;
    tracks.width = 640; tracks.height = 360; tracks.frames = 30;
    tracks.pos.assign(40, std::vector<Vec2>(29, Vec2{100.f, 100.f}));
    AUREA_CHECK(!solve_camera(tracks, SolveOptions{}).ok);
    std::atomic<bool> cancel{true};
    const auto cancelled = solve_camera(tracks, SolveOptions{}, &cancel);
    AUREA_CHECK(!cancelled.ok && cancelled.failure == "cancelado");
    AUREA_CHECK(cancelled.poses.empty());
}

AUREA_TEST(Tracking, LowContrastCornersRemainDetectable) {
    Gray gray;
    gray.width = 160; gray.height = 120;
    gray.px.resize(static_cast<usize>(gray.width) * gray.height);
    for (u32 y = 0; y < gray.height; ++y)
        for (u32 x = 0; x < gray.width; ++x)
            gray.px[static_cast<usize>(y) * gray.width + x] = 0.45f + (((x / 12) + (y / 12)) % 2 ? 0.004f : 0.0f);
    FeatureTracker tracker;
    tracker.add_frame(gray);
    AUREA_CHECK(tracker.tracks().pos.size() >= 20);
    tracker.add_frame(gray);
    u32 persistent = 0;
    for (const auto& track : tracker.tracks().pos)
        if (Tracks2D::present(track[0]) && Tracks2D::present(track[1])) ++persistent;
    AUREA_CHECK(persistent >= 20);
    for (auto& value : gray.px) value = value * .65f + .2f;
    tracker.add_frame(gray);
    u32 exposureStable = 0;
    for (const auto& track : tracker.tracks().pos) {
        if (!Tracks2D::present(track[0]) || !Tracks2D::present(track[2])) continue;
        if (std::hypot(track[2].x - track[0].x, track[2].y - track[0].y) < .1f) ++exposureStable;
    }
    AUREA_CHECK(exposureStable >= 20);
}

AUREA_TEST(Tracking, FeatureTrackerFollowsRenderedPoints) {
    // Quadros desenhados (manchas gaussianas de brilho variado sobre textura
    // suave) com a câmera verdadeira: os rastros batem com a projeção.
    const u32 W = 480, H = 270, N = 40;
    const f64 f = 0.5 * H / std::tan(0.5 * 55.0 * kPiT / 180.0);
    const Scene sc = make_scene(200);
    FeatureTracker ft(TrackMode::Balanced);
    std::vector<std::vector<Vec2>> truth(N);
    for (u32 i = 0; i < N; ++i) {
        Gray g;
        g.width = W;
        g.height = H;
        g.px.assign(static_cast<usize>(W) * H, 0.0f);
        for (u32 y = 0; y < H; ++y) for (u32 x = 0; x < W; ++x) g.px[static_cast<usize>(y) * W + x] = 0.1f;
        const TruthCam c = truth_camera(i, 90);
        truth[i].resize(sc.pts.size(), Vec2{NAN, NAN});
        for (usize k = 0; k < sc.pts.size(); ++k) {
            f64 u, v;
            if (!project_truth(c, sc.pts[k].data(), f, W * 0.5, H * 0.5, u, v)) continue;
            truth[i][k] = Vec2{static_cast<f32>(u), static_cast<f32>(v)};
            const f32 amp = 0.3f + 0.6f * static_cast<f32>((k * 37) % 100) / 100.0f;
            for (int dy = -5; dy <= 5; ++dy) for (int dx = -5; dx <= 5; ++dx) {
                const i32 X = static_cast<i32>(std::floor(u)) + dx, Y = static_cast<i32>(std::floor(v)) + dy;
                if (X < 0 || Y < 0 || X >= static_cast<i32>(W) || Y >= static_cast<i32>(H)) continue;
                const f64 ddx = X - u, ddy = Y - v;
                g.px[static_cast<usize>(Y) * W + static_cast<usize>(X)] += amp * static_cast<f32>(std::exp(-(ddx * ddx + ddy * ddy) / (2.0 * 1.6 * 1.6)));
            }
        }
        ft.add_frame(g);
    }
    // Cada rastro: a mancha verdadeira mais perto no 1º quadro dele; erro no último.
    const Tracks2D& T = ft.tracks();
    f64 sum = 0;
    u32 n = 0, longTracks = 0;
    std::vector<f64> drifts;
    for (const auto& row : T.pos) {
        u32 first = N, last = N;
        for (u32 i = 0; i < N; ++i) if (Tracks2D::present(row[i])) { if (first == N) first = i; last = i; }
        if (first == N || last - first < 10) continue;
        ++longTracks;
        usize best = 0;
        f64 bd = 1e9;
        for (usize k = 0; k < sc.pts.size(); ++k) {
            const Vec2 t = truth[first][k];
            if (t.x != t.x) continue;
            const f64 d = std::hypot(t.x - row[first].x, t.y - row[first].y);
            if (d < bd) { bd = d; best = k; }
        }
        if (bd > 2.0) continue;
        const Vec2 t = truth[last][best];
        if (t.x != t.x) continue;
        // Deriva = quanto o erro (vetor) mudou do 1º ao último quadro do rastro.
        const Vec2 t0 = truth[first][best];
        const f64 ex0 = row[first].x - t0.x, ey0 = row[first].y - t0.y;
        const f64 dr = std::hypot((row[last].x - t.x) - ex0, (row[last].y - t.y) - ey0);
        drifts.push_back(dr);
        sum += dr;
        ++n;
    }
    const f64 drift = n ? sum / n : 1e9;
    std::sort(drifts.begin(), drifts.end());
    const f64 median = drifts.empty() ? 1e9 : drifts[drifts.size() / 2];
    // Um passo isolado: mancha única deslocada (3,37; −1,62) px.
    Gray a, b;
    a.width = b.width = 64;
    a.height = b.height = 64;
    a.px.assign(64 * 64, 0.1f);
    b.px.assign(64 * 64, 0.1f);
    auto blob = [](Gray& g, f64 cx, f64 cy) {
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                g.px[static_cast<usize>(y) * 64 + static_cast<usize>(x)] += 0.8f * static_cast<f32>(std::exp(-((x - cx) * (x - cx) + (y - cy) * (y - cy)) / (2.0 * 1.6 * 1.6)));
    };
    blob(a, 30.0, 32.0);
    blob(b, 33.37, 30.38);
    FeatureTracker one(TrackMode::Balanced);
    one.add_frame(a);
    one.add_frame(b);
    f64 stepErr = 1e9;
    for (const auto& row : one.tracks().pos) {
        if (!Tracks2D::present(row[0]) || !Tracks2D::present(row[1])) continue;
        stepErr = std::min(stepErr, std::hypot((row[1].x - row[0].x) - 3.37, (row[1].y - row[0].y) + 1.62));
    }
    std::printf("    rastreio 2D: %zu rastros, %u longos (>=10 quadros), deriva mediana %.3f px, media %.3f px em %u; passo isolado erro %.4f px\n",
                T.pos.size(), longTracks, median, drift, n, stepErr);
    AUREA_CHECK(longTracks >= 80);
    AUREA_CHECK(n >= 60);
    AUREA_CHECK(median < 0.3);
    AUREA_CHECK(stepErr < 0.02);
}

// -----------------------------------------------------------------------------
// Motor: vídeo → análise em segundo plano → câmera na timeline
// -----------------------------------------------------------------------------
#include "SyntheticVideo.hpp"
#include "aurea/Engine.hpp"
#include "aurea/render/Renderer.hpp"

#include <chrono>
#include <thread>

AUREA_TEST(Tracking, EngineTracksVideoAndPointsStayPinned) {
    using namespace aurea::test;
    SyntheticConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.frameCount = 90;
    cfg.pattern = SyntheticPattern::Scene3D;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.workerCount = 2;
    ec.memoryBudgetBytes = 128ull << 20;
    ec.disableAutosave = true;
    ec.mediaFactory = &factory;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(640, 360, 30.0, "camera").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "cena";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    auto wait = [&] {
        const auto t0 = std::chrono::steady_clock::now();
        while (e.camera_track_status().state == 1 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(120))
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return std::chrono::duration<f64>(std::chrono::steady_clock::now() - t0).count();
    };
    AUREA_CHECK(e.start_camera_track(*layer, 1));
    const f64 secs = wait();
    const Engine::CameraTrackStatus st = e.camera_track_status();
    auto cam = e.apply_camera_track();
    AUREA_CHECK(cam.ok());
    // Os pontos reconstruídos, projetados pela câmera do Aurea, caem onde a
    // mancha verdadeira está no vídeo — no começo, no meio e no fim.
    const std::vector<Vec3> pts = e.camera_track_points();
    const Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    std::vector<f64> errs;
    const auto& truth = scene3d_points();
    for (const Vec3& q : pts) {
        auto proj = [&](i64 f, f64& u, f64& v) {
            const Vec4 c = comp_view_projection(*comp, FrameIndex{f}) * Vec4{q.x, q.y, q.z, 1};
            if (c.w <= 0) return false;
            u = c.x / c.w;
            v = c.y / c.w;
            return true;
        };
        f64 u0, v0;
        if (!proj(0, u0, v0)) continue;
        usize best = truth.size();
        f64 bd = 1.5;
        for (usize k = 0; k < truth.size(); ++k) {
            f64 tu, tv;
            if (!scene3d_project(truth[k], 0, 90, 640, 360, tu, tv)) continue;
            const f64 d = std::hypot(tu - u0, tv - v0);
            if (d < bd) { bd = d; best = k; }
        }
        if (best == truth.size()) continue;
        f64 worst = bd;
        for (i64 f : {45, 89}) {
            f64 u, v, tu, tv;
            if (!proj(f, u, v) || !scene3d_project(truth[best], static_cast<u32>(f), 90, 640, 360, tu, tv)) { worst = 1e9; break; }
            worst = std::max(worst, std::hypot(u - tu, v - tv));
        }
        errs.push_back(worst);
    }
    std::sort(errs.begin(), errs.end());
    const f64 med = errs.empty() ? 1e9 : errs[errs.size() / 2];
    const f64 p90 = errs.empty() ? 1e9 : errs[errs.size() * 9 / 10];
    // Pontos seguidos no vídeo (os "pontos do AE"): no quadro 45, cada um cai
    // perto de uma mancha verdadeira; a maioria entrou no solve.
    std::vector<f32> feat(3 * 1000);
    const u32 nf = e.camera_track_features(45, feat.data(), 1000);
    u32 nearTruth = 0, solved = 0, solvedNear = 0;
    for (u32 k = 0; k < nf; ++k) {
        const bool s1 = feat[k * 3 + 2] > 0.5f;
        solved += s1 ? 1u : 0u;
        for (const auto& X : truth) {
            f64 tu, tv;
            if (scene3d_project(X, 45, 90, 640, 360, tu, tv) && std::hypot(tu - feat[k * 3], tv - feat[k * 3 + 1]) < 2.0) {
                ++nearTruth;
                solvedNear += s1 ? 1u : 0u;
                break;
            }
        }
    }
    std::printf("    pontos no video (quadro 45): %u, %u no solve (%u sobre mancha), %u sobre uma mancha verdadeira\n", nf, solved, solvedNear, nearTruth);
    AUREA_CHECK(nf >= 100 && solved * 2 > nf && nearTruth * 10 >= nf * 8 && solvedNear * 10 >= solved * 8);
    auto* videoLayer=e.project()->timeline().composition(e.project()->timeline().current())->layer(LayerId::unpack(*layer));
    const auto savedTransform=videoLayer->transform;
    videoLayer->transform.position.x+=51;videoLayer->transform.position.y-=27;
    videoLayer->transform.scale.x*=.7f;videoLayer->transform.scale.y*=1.1f;videoLayer->transform.rotation.z=17;
    std::vector<f32> mapped(9000);const auto countMapped=e.camera_track_features_detail(45,mapped.data(),1500);
    const auto projection=comp_view_projection(*comp,FrameIndex{45});
    auto solvedCache=videoLayer->cameraTrack;usize solvedPoint=0;f32 maxFramingError=0;
    for(usize t=0;t<solvedCache->solution.trackSolved.size();++t){
        if(!solvedCache->solution.trackSolved[t])continue;
        const auto point=pts[solvedPoint++];auto q=projection*Vec4{point.x,point.y,point.z,1};
        for(u32 k=0;k<countMapped;++k)if(static_cast<u32>(mapped[k*6+3])==t)maxFramingError=std::max(maxFramingError,std::hypot(q.x/q.w-mapped[k*6],q.y/q.w-mapped[k*6+1]));
    }
    AUREA_CHECK(maxFramingError<.01f);
    // A freehand path has a concave cutout. Test in composition coordinates
    // with the video moved, rotated and scaled, just like the preview.
    const f32 lasso[] = {0, 0, 640, 0, 640, 160, 330, 160, 330, 360, 0, 360};
    u32 expected = 0, cutOut = 0;
    for (u32 i = 0; i < countMapped; ++i) {
        const f32* f = mapped.data() + i * 6;
        if (f[2] < .4f || f[0] < 0 || f[0] > 640 || f[1] < 0 || f[1] > 360) continue;
        if (f[0] <= 330 || f[1] <= 160) ++expected;
        else ++cutOut;
    }
    AUREA_CHECK(expected > 1 && cutOut > 0);
    AUREA_CHECK_EQ(e.select_camera_track_polygon(45, lasso, 6, 0, true), expected);
    const u32 selectedCount = e.camera_track_features_detail(45, mapped.data(), 1500);
    for (u32 i = 0; i < selectedCount; ++i) {
        const f32* f = mapped.data() + i * 6;
        const bool included = f[2] >= .4f && f[0] >= 0 && f[0] <= 640 && f[1] >= 0 && f[1] <= 360
            && (f[0] <= 330 || f[1] <= 160);
        AUREA_CHECK((f[4] != 0) == included);
    }
    const f32 line[] = {0, 0, 10, 10, 20, 20};
    AUREA_CHECK_EQ(e.select_camera_track_polygon(45, line, 3, 0, true), expected);
    AUREA_CHECK_EQ(e.select_camera_track_polygon(-1, lasso, 6, 0, true), expected);
    AUREA_CHECK_EQ(e.select_camera_track_polygon(45, lasso, 6, 2, true), 0u);
    AUREA_CHECK_EQ(e.select_camera_track_polygon(45, lasso, 6, 1, true), expected);
    AUREA_CHECK_EQ(e.select_camera_track_points(nullptr, 0), 0u);
    videoLayer->transform=savedTransform;
    auto* editableCamera = e.project()->timeline().composition(e.project()->timeline().current())->layer(LayerId::unpack(*cam));
    editableCamera->tracks.get_or_create(TrackProperty::PositionX).set(FrameIndex{45}, 987.f);
    const u32 beforeSelection = comp->layers().count();
    AUREA_CHECK(!e.apply_camera_track(45, Vec4{-100,-100,-90,-90}).ok());
    AUREA_CHECK_EQ(comp->layers().count(), beforeSelection);
    AUREA_CHECK(e.apply_camera_track(45, Vec4{0,0,640,360}).ok());
    AUREA_CHECK_EQ(comp->layers().count(), beforeSelection + 1);
    AUREA_CHECK_NEAR(comp->layer(LayerId::unpack(*cam))->tracks.find(TrackProperty::PositionX)->sample_keys(FrameIndex{45}),987.f,.001);
    // De novo, mesmo vídeo e ajustes: do cache, na hora.
    AUREA_CHECK(e.start_camera_track(*layer, 1));
    const Engine::CameraTrackStatus again = e.camera_track_status();
    // Cancelar (outro modo = outra chave de cache): para e não mexe no projeto.
    const u32 layersBefore = comp->layers().count();
    AUREA_CHECK(e.start_camera_track(*layer, 2));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    e.cancel_camera_track();
    const Engine::CameraTrackStatus cancelled = e.camera_track_status();
    std::printf("    camera no motor: estado %u em %.1f s; FOV %.1f (verdade %.1f); erro %.3f px; %u/%u quadros; %u pontos; confianca %.2f; "
                "presos na cena: mediana %.2f px, p90 %.2f px (%zu pontos); cache %d; cancelado %u; %s\n",
                st.state, secs, st.fovDeg, kScene3DFov, st.rmsError, st.framesSolved, st.frames, st.inliers, st.confidence, med, p90,
                errs.size(), again.cached ? 1 : 0, cancelled.state, st.message.c_str());
    AUREA_CHECK(st.state == 2);
    AUREA_CHECK(std::fabs(st.fovDeg - kScene3DFov) < 5.0);
    AUREA_CHECK(st.rmsError < 1.0f);
    AUREA_CHECK(st.framesSolved >= 88);
    AUREA_CHECK(errs.size() >= 50);
    AUREA_CHECK(med < 1.5);
    AUREA_CHECK(again.cached && again.state == 2);
    AUREA_CHECK(cancelled.state == 4);
    AUREA_CHECK(comp->layers().count() == layersBefore);
    const char* savedPath = "aurea_test_tracking_cache.aurea";
    AUREA_CHECK(comp->layer(LayerId::unpack(*layer))->cameraTrack != nullptr);
    AUREA_CHECK(e.save_project(savedPath).ok());
    // Strict load of this exact save: recovery from a stale .bak must never
    // make a broken serialization round trip look successful.
    Project direct;
    LoadReport report;
    std::string loadError;
    const auto loadStatus = ProjectSerializer::load(direct, savedPath, LoadOptions{}, &report, &loadError);
    std::printf("    strict tracking load: version=%u ok=%d partial=%d error=%s\n", report.timelineVersion, loadStatus.ok(), report.partial, loadError.c_str());
    AUREA_CHECK(loadStatus.ok());
    AUREA_CHECK_EQ(report.timelineVersion, kTimelineSectionVersion);
    AUREA_CHECK(e.load_project(savedPath).ok());
    comp = e.project()->timeline().composition(e.project()->timeline().current());
    u64 reopenedVideo = 0;
    comp->layers().for_each([&](LayerId id, const Layer& l) {
        if (l.kind != LayerKind::Video) return;
        reopenedVideo = id.pack();
        AUREA_CHECK(l.cameraTrack != nullptr);
        if (l.cameraTrack) {
            std::printf("    reopened tracking: frames=%u duration=%lld start=%lld offset=%lld fps=%.9f source0=%lld source1=%lld eval1=%.9f\n",
                l.cameraTrack->frames, l.duration().value, l.start.value, l.offset.value, comp->fps(), l.cameraTrack->sourceUs[0], l.cameraTrack->sourceUs[1], l.source_frame(FrameIndex{l.start.value+1}));
        }
    });
    AUREA_CHECK(e.restore_camera_track(reopenedVideo));
    AUREA_CHECK(e.camera_track_status().cached);
    AUREA_CHECK(e.camera_track_status().state == 2);
    const u32 reopenedCount = comp->layers().count();
    AUREA_CHECK(e.apply_camera_track(45, Vec4{0, 0, 640, 360}).ok());
    AUREA_CHECK_EQ(comp->layers().count(), reopenedCount + 1);
    u32 cameras = 0;
    comp->layers().for_each([&](LayerId, const Layer& l) { if (l.kind == LayerKind::Camera) ++cameras; });
    AUREA_CHECK_EQ(cameras, 1u);
    comp->layers().for_each([&](LayerId, const Layer& l){if(l.kind==LayerKind::Camera)AUREA_CHECK(l.camera.active);});
    // Rebase scene coordinates without changing the projected composition.
    auto* mutableComp=e.project()->timeline().composition(e.project()->timeline().current());
    auto cache=mutableComp->layer(LayerId::unpack(reopenedVideo))->cameraTrack;
    std::vector<u32> selectedIds;for(u32 t=0;t<cache->solution.trackSolved.size()&&selectedIds.size()<3;++t)if(cache->solution.trackSolved[t])selectedIds.push_back(t);
    AUREA_CHECK_EQ(e.select_camera_track_points(selectedIds.data(),3),3u);
    f32 ring[64]{};AUREA_CHECK_EQ(e.camera_track_target(45,ring,32),32u);for(auto value:ring)AUREA_CHECK(std::isfinite(value));
    LayerId anchor;mutableComp->layers().for_each([&](LayerId id,const Layer& l){if(l.kind==LayerKind::Null&&l.cameraTrackSource==LayerId::unpack(reopenedVideo))anchor=id;});
    auto screenAnchor=[&](){const auto m=comp_view_projection(*mutableComp,FrameIndex{45})*layer_world_3d(*mutableComp,*mutableComp->layer(anchor),FrameIndex{45});const auto q=m*Vec4{0,0,0,1};return Vec2{q.x/q.w,q.y/q.w};};
    const auto screenBefore=screenAnchor();AUREA_CHECK(e.calibrate_camera_scene(0));const auto screenOrigin=screenAnchor();AUREA_CHECK_NEAR(screenBefore.x,screenOrigin.x,.01);AUREA_CHECK_NEAR(screenBefore.y,screenOrigin.y,.01);
    AUREA_CHECK(e.calibrate_camera_scene(1));const auto screenGround=screenAnchor();AUREA_CHECK_NEAR(screenBefore.x,screenGround.x,.01);AUREA_CHECK_NEAR(screenBefore.y,screenGround.y,.01);
    AUREA_CHECK_EQ(e.select_camera_track_points(selectedIds.data(),2),2u);AUREA_CHECK(e.calibrate_camera_scene(2,100));const auto screenScale=screenAnchor();AUREA_CHECK_NEAR(screenBefore.x,screenScale.x,.01);AUREA_CHECK_NEAR(screenBefore.y,screenScale.y,.01);
    auto calibratedPoints=e.camera_track_points();AUREA_CHECK(calibratedPoints.size()>2);if(calibratedPoints.size()>2)AUREA_CHECK_NEAR((calibratedPoints[0]-calibratedPoints[1]).length(),100,.02);
    AUREA_CHECK(e.save_project(savedPath).ok());AUREA_CHECK(e.load_project(savedPath).ok());
    mutableComp=e.project()->timeline().composition(e.project()->timeline().current());u64 calibratedVideo=0;mutableComp->layers().for_each([&](LayerId id,const Layer& l){if(l.kind==LayerKind::Video)calibratedVideo=id.pack();});
    AUREA_CHECK(e.restore_camera_track(calibratedVideo));AUREA_CHECK(e.apply_camera_track(-1,{},0).ok());
    auto* video=mutableComp->layer(LayerId::unpack(calibratedVideo));
    const auto speed=video->speed;video->speed=2;
    AUREA_CHECK(!e.restore_camera_track(calibratedVideo));AUREA_CHECK(!e.calibrate_camera_scene(0));AUREA_CHECK(!e.apply_camera_track().ok());
    video->speed=speed;AUREA_CHECK(e.restore_camera_track(calibratedVideo));
    auto* media=e.project()->asset(video->source);const auto originalPath=media->sourcePath;media->sourcePath="replacement-video";
    AUREA_CHECK(!e.restore_camera_track(calibratedVideo));AUREA_CHECK(!e.apply_camera_track().ok());
    media->sourcePath=originalPath;AUREA_CHECK(e.restore_camera_track(calibratedVideo));
    AUREA_CHECK(e.new_project(640, 360, 30.0, "Another project").ok());
    AUREA_CHECK_EQ(e.camera_track_status().state, 0u);
    AUREA_CHECK(!e.apply_camera_track().ok());
    std::remove(savedPath);
    e.shutdown();
}

// Auditoria de 12/10/2026: desfazer outra edição não apaga a análise (ela
// não é passo de desfazer) e um "resolver de novo" cancelado não trava a
// solução que já existia.
AUREA_TEST(Tracking, UndoKeepsTheAnalysisAndCancelledResolveKeepsTheSolve) {
    using namespace aurea::test;
    SyntheticConfig cfg;
    cfg.width = 640;
    cfg.height = 360;
    cfg.frameCount = 60;
    cfg.pattern = SyntheticPattern::Scene3D;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.workerCount = 2;
    ec.memoryBudgetBytes = 128ull << 20;
    ec.disableAutosave = true;
    ec.mediaFactory = &factory;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(640, 360, 30.0, "camera undo").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "cena";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    auto wait = [&] {
        const auto t0 = std::chrono::steady_clock::now();
        while (e.camera_track_status().state == 1 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(120))
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
    };
    AUREA_CHECK(e.start_camera_track(*layer, 0));
    wait();
    AUREA_CHECK_EQ(e.camera_track_status().state, 2u);
    auto video = [&] {
        return e.project()->timeline().composition(e.project()->timeline().current())->layer(LayerId::unpack(*layer));
    };
    AUREA_CHECK(video() && video()->cameraTrack != nullptr);
    // Outra edição (importar uma imagem) e desfazer: antes a análise sumia junto.
    const std::vector<u8> rgba(8u * 8u * 4u, 128);
    AUREA_CHECK(e.import_image(rgba.data(), 8, 8, "img").ok());
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(e.restore_camera_track(*layer));
    AUREA_CHECK_EQ(e.camera_track_status().state, 2u);
    AUREA_CHECK(video() && video()->cameraTrack != nullptr);
    AUREA_CHECK(e.apply_camera_track(-1, {}, 0).ok());
    // "Resolver de novo" cancelado: a solução anterior continua utilizável.
    AUREA_CHECK(e.refine_camera_track(false, 0, 0));
    e.cancel_camera_track();
    wait();
    const auto t0 = std::chrono::steady_clock::now();
    while (e.camera_track_status().state != 2 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(30))
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    AUREA_CHECK_EQ(e.camera_track_status().state, 2u);
    AUREA_CHECK(e.restore_camera_track(*layer));
    AUREA_CHECK_EQ(e.camera_track_status().state, 2u);
    AUREA_CHECK(e.apply_camera_track(-1, {}, 0).ok());
    e.shutdown();
}

AUREA_TEST(Tracking, BenchTracker1080p10s) {
    const char* v = std::getenv("AUREA_BENCH");
    if (!v || *v != '1') { std::printf("    (pulado: AUREA_BENCH=1 para medir)\n"); return; }
    using namespace aurea::test;
    SyntheticConfig cfg;
    cfg.width = 1920;
    cfg.height = 1080;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::Scene3D;
    SyntheticFactory factory(cfg);
    for (u32 mode : {0u, 1u, 2u}) {
        Engine e;
        EngineConfig ec;
        ec.workerCount = 2;
        ec.memoryBudgetBytes = 512ull << 20;
        ec.disableAutosave = true;
        ec.mediaFactory = &factory;
        if (!e.initialize(ec).ok() || !e.new_project(1920, 1080, 30.0, "bench").ok()) return;
        VideoImport imp;
        imp.sourcePath = "sintetico";
        auto layer = e.import_video(imp);
        if (!layer.ok()) return;
        const auto t0 = std::chrono::steady_clock::now();
        AUREA_CHECK(e.start_camera_track(*layer, mode));
        while (e.camera_track_status().state == 1) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const f64 secs = std::chrono::duration<f64>(std::chrono::steady_clock::now() - t0).count();
        const Engine::CameraTrackStatus st = e.camera_track_status();
        std::printf("    Tracker 1080p 10 s modo %u: %.1f s (%.1f quadros/s); FOV %.1f; erro %.2f px; %u/%u quadros; %u pontos\n", mode, secs,
                    st.frames / secs, st.fovDeg, st.rmsError, st.framesSolved, st.frames, st.inliers);
        e.shutdown();
    }
}

// Opt-in, real-footage acceptance probe. Input is tightly packed 480x360
// grayscale at source cadence, not a synthetic scene. CSV retains stable track
// ids and observations for an independent visual reprojection inspection.
AUREA_TEST(Tracking, RealFootageProbe) {
    const char* path = std::getenv("AUREA_TRACKING_FOOTAGE");
    if (!path) { std::printf("    (skipped: AUREA_TRACKING_FOOTAGE)\n"); return; }
    FILE* input = std::fopen(path, "rb");
    AUREA_CHECK(input != nullptr);
    if (!input) return;
    const auto started = std::chrono::steady_clock::now();
    FeatureTracker tracker(TrackMode::Balanced);
    Gray frame; frame.width = 480; frame.height = 360; frame.px.resize(480 * 360);
    std::vector<u8> bytes(frame.px.size());
    while (tracker.tracks().frames < 1800 && std::fread(bytes.data(), 1, bytes.size(), input) == bytes.size()) {
        for (usize i = 0; i < bytes.size(); ++i) frame.px[i] = bytes[i] / 255.0f;
        tracker.add_frame(frame);
    }
    std::fclose(input);
    const auto tracked = std::chrono::steady_clock::now();
    SolveOptions options;
    if (const char* fov = std::getenv("AUREA_TRACKING_FOV")) options.knownFovDeg = std::strtof(fov, nullptr);
    const auto solution = solve_camera(tracker.tracks(), options);
    const auto ended = std::chrono::steady_clock::now();
    const auto& tracks = tracker.tracks();
    std::printf("    REAL FOOTAGE: ok=%d rotationOnly=%d frames=%u/%u tracks=%zu inliers=%u fov=%.4f rms=%.4f confidence=%.4f extraction=%.3fs solve=%.3fs failure=%s\n",
        solution.ok, solution.rotationOnly, solution.framesSolved, tracks.frames, tracks.pos.size(), solution.inliers,
        solution.fovY / kDeg2Rad, solution.rmsError, solution.confidence,
        std::chrono::duration<f64>(tracked - started).count(), std::chrono::duration<f64>(ended - tracked).count(), solution.failure.c_str());
    const std::string base = std::string(path) + ".probe";
    FILE* poses = std::fopen((base + "-poses.csv").c_str(), "w");
    if (poses) {
        std::fprintf(poses, "frame,valid,fov,r00,r01,r02,r10,r11,r12,r20,r21,r22,tx,ty,tz\n");
        for (usize f = 0; f < solution.poses.size(); ++f) {
            const auto& p = solution.poses[f];
            std::fprintf(poses, "%zu,%d,%.9g", f, p.valid, solution.fovY);
            for (f64 v : p.R) std::fprintf(poses, ",%.12g", v);
            for (f64 v : p.t) std::fprintf(poses, ",%.12g", v);
            std::fprintf(poses, "\n");
        }
        std::fclose(poses);
    }
    FILE* obs = std::fopen((base + "-observations.csv").c_str(), "w");
    if (obs) {
        std::fprintf(obs, "track,frame,u,v,solved,x,y,z\n");
        usize pointIndex = 0;
        for (usize t = 0; t < tracks.pos.size(); ++t) {
            const bool solved = t < solution.trackSolved.size() && solution.trackSolved[t] && !solution.rotationOnly && pointIndex < solution.points.size();
            const Vec3 p = solved ? solution.points[pointIndex++] : Vec3{};
            for (u32 f = 0; f < tracks.frames; ++f) if (Tracks2D::present(tracks.pos[t][f]))
                std::fprintf(obs, "%zu,%u,%.7g,%.7g,%d,%.9g,%.9g,%.9g\n", t, f, tracks.pos[t][f].x, tracks.pos[t][f].y, solved, p.x, p.y, p.z);
        }
        std::fclose(obs);
    }
    AUREA_CHECK(tracks.frames >= 300);
    AUREA_CHECK(solution.ok);
    AUREA_CHECK(!solution.rotationOnly);
    AUREA_CHECK(solution.framesSolved == tracks.frames);
}

// =============================================================================
//  Tipo de tomada (zoom variável), distorção da lente e cena quase plana.
//  Cenas sintéticas com câmera, pontos, focal por quadro e k1/k2 conhecidos;
//  o "antes" é o caminho de sempre (FOV fixa, sem lente, matriz essencial).
// =============================================================================
namespace {

struct SceneGen {
    f64 fovStart = 55, fovEnd = 55;   // FOV vertical (graus); muda com smoothstep no trecho
    f64 k1 = 0, k2 = 0;               // distorção (meia altura = 1)
    f64 noise = 0.3;
    bool flat = false;                // pontos num chão inclinado (cena plana)
    bool tripod = false;              // centro parado: só gira
    u32 points = 260;
};

f64 scene_fov(const SceneGen& g, u32 i, u32 n) {
    const f64 u = static_cast<f64>(i) / static_cast<f64>(n - 1), s = u * u * (3 - 2 * u);
    return g.fovStart + (g.fovEnd - g.fovStart) * s;
}

Tracks2D scene_tracks(const SceneGen& g, u32 W, u32 H, u32 N) {
    std::vector<std::array<f64, 3>> pts;
    std::mt19937 rng(42u);
    std::uniform_real_distribution<f64> ux(-5.0, 5.0), uy(-3.0, 3.0), uz(5.0, 12.0);
    for (u32 i = 0; i < g.points; ++i) {
        if (g.flat) { const f64 z = uz(rng), x = ux(rng) * 1.4; pts.push_back({x, 1.8 + 0.05 * z, z}); }
        else pts.push_back({ux(rng), uy(rng), uz(rng)});
    }
    Tracks2D T;
    T.frames = N; T.width = W; T.height = H;
    std::mt19937 nrng(5u);
    std::normal_distribution<f64> noise(0.0, g.noise);
    const f64 halfH = 0.5 * H;
    for (const auto& X : pts) {
        std::vector<Vec2> row(N, Vec2{NAN, NAN});
        u32 seen = 0;
        for (u32 i = 0; i < N; ++i) {
            const f64 f = 0.5 * H / std::tan(0.5 * scene_fov(g, i, N) * kPiT / 180.0);
            f64 u, v;
            TruthCam cam = truth_camera(i, N);
            if (g.tripod) cam.C[0] = cam.C[1] = cam.C[2] = 0.0;
            if (!project_truth(cam, X.data(), f, 0, 0, u, v)) continue;
            const f64 s = (u * u + v * v) / (halfH * halfH), d = 1 + g.k1 * s + g.k2 * s * s;
            u = u * d + W * 0.5; v = v * d + H * 0.5;
            if (u > 8 && v > 8 && u < W - 8 && v < H - 8) {
                row[i] = Vec2{static_cast<f32>(u + noise(nrng)), static_cast<f32>(v + noise(nrng))};
                ++seen;
            }
        }
        if (seen >= 2) T.pos.push_back(std::move(row));
    }
    return T;
}

struct SolveReport { f64 posErr = 1e9, rotErr = 1e9, fovErr = 1e9; };
SolveReport check_solution(const CameraSolution& s, const SceneGen& g, u32 N, const char* what) {
    SolveReport r;
    if (s.ok) {
        compare(s, N, r.posErr, r.rotErr);
        if (g.tripod) r.posErr = 0;   // tripé: sem caminho para comparar
        r.fovErr = 0;
        for (u32 i = 0; i < N; ++i) r.fovErr = std::max(r.fovErr, std::fabs(s.fov_at(i) * 180.0 / kPiT - scene_fov(g, i, N)));
    }
    std::printf("    %s: %s metodo %u tomada %u; FOV %.2f -> %.2f (pior erro %.2f graus); k1 %.4f k2 %.4f (lente %d, k2 %d); "
                "erro %.3f px (medio %.3f px da fonte); %u/%u quadros; posicao %.2f%%, rotacao %.2f graus %s\n",
                what, s.ok ? "ok" : "falhou", s.method, s.shotType, s.fovY * 180.0 / kPiT, s.fov_at(N - 1) * 180.0 / kPiT, r.fovErr,
                s.k1, s.k2, s.lensSolved ? 1 : 0, s.k2Solved ? 1 : 0, s.rmsError, s.averageErrorPx, s.framesSolved, N,
                r.posErr * 100.0, r.rotErr, s.failure.c_str());
    return r;
}

} // namespace

AUREA_TEST(Tracking, VariableZoomRecoversPerFrameFocal) {
    // Zoom de 55° para 40° durante o travelling. Medido: FOV fixa sai com
    // 29° e a câmera 150% fora do caminho; zoom variável erra < 0,3°.
    const u32 W = 640, H = 360, N = 90;
    SceneGen g;
    g.fovStart = 55; g.fovEnd = 40;
    const Tracks2D T = scene_tracks(g, W, H, N);
    const SolveReport fixed = check_solution(solve_camera(T, SolveOptions{}), g, N, "zoom com FOV fixa (antes)");
    SolveOptions o;
    o.shotType = static_cast<u32>(ShotType::VariableZoom);
    o.sourceScale = 3.0f;   // 1920×1080 analisado em 640×360
    const CameraSolution s = solve_camera(T, o);
    const SolveReport zoom = check_solution(s, g, N, "zoom variavel");
    AUREA_CHECK(s.ok);
    AUREA_CHECK_EQ(s.shotType, static_cast<u8>(ShotType::VariableZoom));
    AUREA_CHECK_EQ(s.frameFovY.size(), static_cast<usize>(N));
    AUREA_CHECK(zoom.fovErr < 1.0);          // FOV de cada quadro
    AUREA_CHECK(zoom.posErr < 0.03);
    AUREA_CHECK(zoom.rotErr < 0.5);
    AUREA_CHECK(zoom.fovErr < fixed.fovErr);
    AUREA_CHECK(zoom.posErr < fixed.posErr);
    // Erro médio em px da FONTE (3× a análise) e por quadro.
    AUREA_CHECK_EQ(s.frameErrorPx.size(), static_cast<usize>(N));
    AUREA_CHECK(s.averageErrorPx > 0.0f && s.averageErrorPx < 3.0f * 0.8f);
    AUREA_CHECK(std::all_of(s.frameErrorPx.begin(), s.frameErrorPx.end(), [](f32 e) { return e >= 0.0f && e < 3.0f * 2.0f; }));
    // Tripé com zoom (50° → 36°): o giro continua só giro e a focal acompanha.
    SceneGen pan;
    pan.tripod = true; pan.fovStart = 50; pan.fovEnd = 36; pan.points = 220;
    const Tracks2D P = scene_tracks(pan, W, H, N);
    const CameraSolution panFixed = solve_camera(P, SolveOptions{});
    const SolveReport panBefore = check_solution(panFixed, pan, N, "tripe com zoom, FOV fixa (antes)");
    const CameraSolution panZoom = solve_camera(P, o);
    const SolveReport panAfter = check_solution(panZoom, pan, N, "tripe com zoom, zoom variavel");
    AUREA_CHECK(panZoom.ok && panZoom.rotationOnly);
    AUREA_CHECK_EQ(panZoom.method, static_cast<u8>(SolveMethod::Tripod));
    AUREA_CHECK(panAfter.fovErr < 1.0 && panAfter.rotErr < 0.5);
    AUREA_CHECK(panAfter.fovErr < panBefore.fovErr);
}

AUREA_TEST(Tracking, LensDistortionK1IsRecoveredWithTheCamera) {
    // Barril k1 = −0,06 (meia altura = 1). Medido: sem lente a FOV sai 34,8°
    // (verdade 60°) e a câmera 12% fora; com lente k1 −0,060 e FOV 59,9°.
    const u32 W = 640, H = 360, N = 90;
    SceneGen g;
    g.fovStart = g.fovEnd = 60; g.k1 = -0.06;
    const Tracks2D T = scene_tracks(g, W, H, N);
    const SolveReport off = check_solution(solve_camera(T, SolveOptions{}), g, N, "barril sem lente (antes)");
    SolveOptions o;
    o.lens = 1;
    const CameraSolution s = solve_camera(T, o);
    const SolveReport on = check_solution(s, g, N, "barril com lente");
    AUREA_CHECK(s.ok && s.lensSolved);
    AUREA_CHECK(std::fabs(s.k1 - g.k1) < 0.01);
    AUREA_CHECK(std::fabs(s.k2) < 0.02);
    AUREA_CHECK(on.fovErr < 2.0);
    AUREA_CHECK(on.posErr < 0.03 && on.rotErr < 0.5);
    AUREA_CHECK(on.fovErr < off.fovErr && on.posErr < off.posErr);
    // O modelo de ida e volta é o mesmo do efeito e do overlay.
    for (const Vec2 p : {Vec2{0.3f, -0.2f}, Vec2{1.6f, 0.9f}, Vec2{-1.2f, 0.7f}}) {
        const Vec2 d = lens_distort(p, s.k1, s.k2), back = lens_undistort(d, s.k1, s.k2);
        AUREA_CHECK_NEAR(back.x, p.x, 1e-4);
        AUREA_CHECK_NEAR(back.y, p.y, 1e-4);
    }
    // Sem distorção nos dados, a lente ligada não inventa uma.
    SceneGen clean = g;
    clean.k1 = 0;
    const CameraSolution none = solve_camera(scene_tracks(clean, W, H, N), o);
    (void)check_solution(none, clean, N, "sem distorcao, lente ligada");
    AUREA_CHECK(none.ok && std::fabs(none.k1) < 0.005 && !none.k2Solved);
}

AUREA_TEST(Tracking, MostlyFlatSceneSolvesWhereTheEssentialFails) {
    // Todos os pontos num chão: a essencial (8 pontos) é degenerada. Medido:
    // o caminho típico "resolve" com erro baixo (0,7 px) e a câmera 96% fora
    // do caminho, 66° de rotação; a homografia acerta (< 1%, < 0,5°).
    const u32 W = 640, H = 360, N = 90;
    SceneGen g;
    g.flat = true; g.points = 300;
    const Tracks2D T = scene_tracks(g, W, H, N);
    SolveOptions typical;
    typical.motion = static_cast<u32>(SolveMethod::Typical);
    const SolveReport before = check_solution(solve_camera(T, typical), g, N, "chao, metodo tipico (antes)");
    SolveOptions flat;
    flat.motion = static_cast<u32>(SolveMethod::FlatScene);
    const CameraSolution s = solve_camera(T, flat);
    const SolveReport after = check_solution(s, g, N, "chao, cena quase plana");
    AUREA_CHECK(s.ok);
    AUREA_CHECK_EQ(s.method, static_cast<u8>(SolveMethod::FlatScene));
    AUREA_CHECK(after.posErr < 0.03 && after.rotErr < 1.0 && after.fovErr < 3.0);
    AUREA_CHECK(after.posErr < before.posErr && after.rotErr < before.rotErr);
    // Automático: a homografia ganha com folga e o método diz isso.
    const CameraSolution autoSolve = solve_camera(T, SolveOptions{});
    const SolveReport autoReport = check_solution(autoSolve, g, N, "chao, automatico");
    AUREA_CHECK(autoSolve.ok && autoSolve.method == static_cast<u8>(SolveMethod::FlatScene));
    AUREA_CHECK(autoReport.posErr < 0.03);
}

AUREA_TEST(Tracking, ZoomAndLensSurviveProjectSave) {
    // A análise com zoom e lente grava e reabre (v50) com tudo o que o solve deu.
    const u32 W = 640, H = 360, N = 60;
    SceneGen g;
    g.fovStart = 50; g.fovEnd = 42; g.k1 = -0.04;
    const Tracks2D T = scene_tracks(g, W, H, N);
    SolveOptions o;
    o.shotType = static_cast<u32>(ShotType::VariableZoom);
    o.lens = 1;
    const CameraSolution s = solve_camera(T, o);
    (void)check_solution(s, g, N, "zoom + lente (gravacao)");
    AUREA_CHECK(s.ok);
    if (!s.ok) return;
    Engine e;
    EngineConfig config; config.workerCount = 1; config.disableAutosave = true;
    AUREA_CHECK(e.initialize(config).ok());
    AUREA_CHECK(e.new_project(W, H, 30, nullptr).ok());
    std::vector<u8> pixels(static_cast<usize>(W) * H * 4, 128);
    const auto imported = e.import_image(pixels.data(), W, H, "camera lens");
    AUREA_CHECK(imported.ok());
    if (!imported.ok()) return;
    auto* comp = e.project()->timeline().composition(e.project()->timeline().current());
    auto data = std::make_shared<CameraTrackData>();
    data->solution = s; data->tracks = T; data->frames = N; data->analysisW = W; data->analysisH = H;
    for (u32 i = 0; i < N; ++i) data->sourceUs.push_back(static_cast<i64>(i) * 33333);
    comp->layer(LayerId::unpack(*imported))->cameraTrack = data;
    const char* path = "aurea_test_camera_lens.aurea";
    AUREA_CHECK(e.save_project(path).ok());
    Project direct;
    LoadReport report;
    AUREA_CHECK(ProjectSerializer::load(direct, path, LoadOptions{}, &report).ok());
    AUREA_CHECK_EQ(report.timelineVersion, kTimelineSectionVersion);
    AUREA_CHECK(e.load_project(path).ok());
    comp = e.project()->timeline().composition(e.project()->timeline().current());
    bool found = false;
    comp->layers().for_each([&](LayerId, const Layer& l) {
        if (!l.cameraTrack) return;
        found = true;
        const auto& r = l.cameraTrack->solution;
        AUREA_CHECK_EQ(r.shotType, s.shotType);
        AUREA_CHECK_EQ(r.method, s.method);
        AUREA_CHECK_EQ(r.k1, s.k1);
        AUREA_CHECK_EQ(r.k2, s.k2);
        AUREA_CHECK_EQ(r.lensSolved, s.lensSolved);
        AUREA_CHECK(r.frameFovY == s.frameFovY);
        AUREA_CHECK(r.frameErrorPx == s.frameErrorPx);
        AUREA_CHECK_EQ(r.averageErrorPx, s.averageErrorPx);
    });
    AUREA_CHECK(found);
    e.shutdown();
    std::remove(path);
    std::remove((std::string(path) + ".bak").c_str());
}
