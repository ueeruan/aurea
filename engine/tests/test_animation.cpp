// Testes do motor de keyframes.
//
// O que estes testes protegem: a avaliação acontece ~150 mil vezes por segundo
// num projeto grande. Um erro aqui não trava o app — ele faz a animação sair
// sutilmente errada, que é o tipo de bug que ninguém reporta e todo mundo sente.
#include "TestFramework.hpp"
#include "aurea/animation/Curve.hpp"
#include "aurea/animation/TemporalEase.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

using namespace aurea;

AUREA_TEST(Track, SpeedGraphTangentPreservesOtherHandleAndPower) {
    f32 h[] = {0.f, 0.f, .58f, 1.f};
    f32 x = 2.f / 3.f, v = 40.f;
    AUREA_CHECK(speed_graph_tangent(h, true, 1, 300.f, x, v, true));
    AUREA_CHECK_EQ(h[0], 0.f);
    AUREA_CHECK_EQ(h[1], 0.f);
    AUREA_CHECK_NEAR(h[2], x, 1e-6);
    AUREA_CHECK(speed_graph_tangent(h, true, 1, 300.f, x, v, false));
    AUREA_CHECK_NEAR(v, 40.f, .001);

    x = .5f; v = -4.f;
    AUREA_CHECK(speed_graph_tangent(h, false, 2, 1.f, x, v, true));
    AUREA_CHECK_EQ(h[1], 0.f);
    v = -8.f;
    AUREA_CHECK(speed_graph_tangent(h, false, 3, 1.f, x, v, true));
    AUREA_CHECK_NEAR(h[1], -1.f, 1e-6);
    v = 1e6f;
    AUREA_CHECK(speed_graph_tangent(h, false, 1, 1.f, x, v, true));
    AUREA_CHECK_EQ(h[1], 3.f);
    AUREA_CHECK(speed_graph_tangent(h, true, 1, 1.f, x, v, true));
    AUREA_CHECK_EQ(h[3], -2.f);
    AUREA_CHECK(!speed_graph_tangent(h, false, 1, 0.f, x, v, false));
}

AUREA_TEST(Track, ShutterSubframesPreserveHoldCurvesAndReverseSampling) {
    Track hold;
    hold.set(FrameIndex{0}, 7.f, Interpolation::Hold);
    hold.set(FrameIndex{1}, 99.f);
    AUREA_CHECK_EQ(hold.sample_f(.999), 7.f);
    AUREA_CHECK_EQ(hold.sample_f(1.), 99.f);
    AUREA_CHECK_EQ(hold.sample_f(-.25), 7.f);
    Track curve;
    curve.set(FrameIndex{0}, 0.f, Interpolation::EaseIn);
    curve.set(FrameIndex{1}, 100.f);
    AUREA_CHECK_NEAR(curve.sample_f(.75), 56.25f, 1e-4);
    AUREA_CHECK_NEAR(curve.sample_f(.25), 6.25f, 1e-4);
    curve.keys[0].interp = Interpolation::Bezier;
    curve.keys[0].bx1 = .1f; curve.keys[0].by1 = .8f;
    curve.keys[0].bx2 = .7f; curve.keys[0].by2 = .9f;
    AUREA_CHECK_NEAR(curve.sample_f(.37), 100 * keyframe_ease(curve.keys[0], .37f), 1e-4);
    for (i64 frame = -2; frame <= 3; ++frame)
        AUREA_CHECK_EQ(curve.sample_f(static_cast<f64>(frame)), curve.sample(FrameIndex{frame}));
    AUREA_CHECK_EQ(curve.value_or_f(std::numeric_limits<f64>::quiet_NaN(), 42.f), 42.f);
    curve.keys[0].interp = Interpolation::Linear;
    curve.set(FrameIndex{2}, 300.f);
    AUREA_CHECK_NEAR(curve.sample_f(1.75), 250.f, 1e-4);
    AUREA_CHECK_NEAR(curve.sample_f(.25), 25.f, 1e-4);
    AUREA_CHECK_NEAR(curve.sample_f(1.25), 150.f, 1e-4);
}

AUREA_TEST(Track, EmptyTrackReturnsStatic) {
    Track t;
    t.staticValue = 0.75f;
    AUREA_CHECK_NEAR(t.sample(FrameIndex{100}), 0.75f, 1e-6);
}

AUREA_TEST(Track, SingleKeyframeIsConstant) {
    Track t;
    t.set(FrameIndex{10}, 0.5f);
    // Antes, no ponto e depois: o valor de um único keyframe vale para toda a
    // timeline. É o que o usuário espera ao animar uma propriedade pela
    // primeira vez — ele não quer que a camada suma antes do keyframe.
    AUREA_CHECK_NEAR(t.sample(FrameIndex{0}), 0.5f, 1e-6);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{10}), 0.5f, 1e-6);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{500}), 0.5f, 1e-6);
}

AUREA_TEST(Track, LinearInterpolationMidpoint) {
    Track t;
    t.set(FrameIndex{0}, 0.0f);
    t.set(FrameIndex{100}, 1.0f);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{50}), 0.5f, 1e-5);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{25}), 0.25f, 1e-5);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{75}), 0.75f, 1e-5);
}

AUREA_TEST(Track, SampleBeforeFirstKeyframeClamps) {
    Track t;
    t.set(FrameIndex{50}, 0.2f);
    t.set(FrameIndex{100}, 0.9f);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{0}), 0.2f, 1e-6);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{49}), 0.2f, 1e-6);
}

AUREA_TEST(Track, SampleAfterLastKeyframeClamps) {
    Track t;
    t.set(FrameIndex{0}, 0.2f);
    t.set(FrameIndex{50}, 0.9f);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{500}), 0.9f, 1e-6);
}

AUREA_TEST(Track, HoldKeepsLeftValueUntilNext) {
    Track t;
    t.set(FrameIndex{0}, 0.0f, Interpolation::Hold);
    t.set(FrameIndex{100}, 1.0f);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{99}), 0.0f, 1e-6);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{100}), 1.0f, 1e-6);
}

AUREA_TEST(Track, SetAtExistingTimeReplaces) {
    Track t;
    t.set(FrameIndex{10}, 1.0f);
    t.set(FrameIndex{20}, 2.0f);
    t.set(FrameIndex{10}, 5.0f);
    AUREA_CHECK_EQ(t.keys.size(), static_cast<usize>(2));
    AUREA_CHECK_NEAR(t.sample(FrameIndex{10}), 5.0f, 1e-6);
}

AUREA_TEST(Track, InsertKeepsSortedOrder) {
    Track t;
    t.set(FrameIndex{50}, 0.5f);
    t.set(FrameIndex{10}, 0.1f);
    t.set(FrameIndex{90}, 0.9f);
    t.set(FrameIndex{30}, 0.3f);
    AUREA_CHECK_EQ(t.keys.size(), static_cast<usize>(4));
    for (usize i = 1; i < t.keys.size(); ++i) {
        AUREA_CHECK(t.keys[i - 1].time.value < t.keys[i].time.value);
    }
}

AUREA_TEST(Track, RemoveExistingKeyframe) {
    Track t;
    t.set(FrameIndex{10}, 1.0f);
    t.set(FrameIndex{20}, 2.0f);
    AUREA_CHECK(t.remove(FrameIndex{10}));
    AUREA_CHECK_EQ(t.keys.size(), static_cast<usize>(1));
    AUREA_CHECK(!t.remove(FrameIndex{999}));
}

AUREA_TEST(Track, MoveKeyframePreservesOrder) {
    Track t;
    t.set(FrameIndex{0}, 0.0f);
    t.set(FrameIndex{10}, 1.0f);
    t.set(FrameIndex{20}, 2.0f);
    const u32 idx = t.move(FrameIndex{10}, FrameIndex{25});
    AUREA_CHECK(idx != kInvalidIndex);
    AUREA_CHECK_EQ(t.keys.back().time.value, static_cast<i64>(25));
    AUREA_CHECK_NEAR(t.keys.back().value, 1.0f, 1e-6);
}

AUREA_TEST(Track, MoveOntoExistingReplaces) {
    Track t;
    t.set(FrameIndex{0}, 0.0f);
    t.set(FrameIndex{10}, 1.0f);
    t.set(FrameIndex{20}, 2.0f);
    t.move(FrameIndex{10}, FrameIndex{20});
    // O destino é substituído: arrastar um keyframe sobre outro sobrepõe.
    AUREA_CHECK_EQ(t.keys.size(), static_cast<usize>(2));
    AUREA_CHECK_NEAR(t.sample(FrameIndex{20}), 1.0f, 1e-6);
}

AUREA_TEST(Track, SetInterpolationOnlyTouchesBezierFieldsForBezier) {
    Track t;
    t.set(FrameIndex{0}, 0.0f);
    t.set_interpolation(FrameIndex{0}, Interpolation::Linear, 0.9f, 0.9f, 0.9f, 0.9f);
    // Voltar para linear não deve gravar control points — se gravasse, um
    // clique acidental em "linear" apagaria a curva configurada.
    AUREA_CHECK_NEAR(t.keys[0].bx1, 0.33f, 1e-6);
    t.set_interpolation(FrameIndex{0}, Interpolation::Bezier, 0.1f, 0.2f, 0.3f, 0.4f);
    AUREA_CHECK_NEAR(t.keys[0].bx1, 0.1f, 1e-6);
    AUREA_CHECK_NEAR(t.keys[0].by2, 0.4f, 1e-6);
}

AUREA_TEST(Track, FindBeforeHandlesAllPositions) {
    Track t;
    t.set(FrameIndex{10}, 1.0f);
    t.set(FrameIndex{20}, 2.0f);
    t.set(FrameIndex{30}, 3.0f);

    AUREA_CHECK_EQ(t.find_before(FrameIndex{5}), kInvalidIndex);
    AUREA_CHECK_EQ(t.find_before(FrameIndex{10}), static_cast<u32>(0));
    AUREA_CHECK_EQ(t.find_before(FrameIndex{15}), static_cast<u32>(0));
    AUREA_CHECK_EQ(t.find_before(FrameIndex{20}), static_cast<u32>(1));
    AUREA_CHECK_EQ(t.find_before(FrameIndex{1000}), static_cast<u32>(2));
}

AUREA_TEST(TrackSet, GetOrCreateReturnsSameTrack) {
    TrackSet set;
    Track& a = set.get_or_create(TrackProperty::Opacity);
    Track& b = set.get_or_create(TrackProperty::Opacity);
    AUREA_CHECK(&a == &b);
    AUREA_CHECK_EQ(set.size(), static_cast<u32>(1));
}

AUREA_TEST(TrackSet, EffectParamsAreDistinctKeyed) {
    TrackSet set;
    // Duas propriedades de dois efeitos diferentes: sem a chave composta, a
    // animação de um efeito alimentaria o outro.
    set.set_static(TrackProperty::EffectParam, 1.0f, 0, 0);
    set.set_static(TrackProperty::EffectParam, 2.0f, 0, 1);
    set.set_static(TrackProperty::EffectParam, 3.0f, 1, 0);
    AUREA_CHECK_EQ(set.size(), static_cast<u32>(3));

    const Track* t = set.find(TrackProperty::EffectParam, 0, 1);
    AUREA_CHECK(t != nullptr);
    AUREA_CHECK_NEAR(t->staticValue, 2.0f, 1e-6);
}

AUREA_TEST(TrackSet, HasAnimationOnlyWithMultipleKeyframes) {
    TrackSet set;
    set.set_static(TrackProperty::Opacity, 0.5f);
    AUREA_CHECK(!set.has_animation());

    set.get_or_create(TrackProperty::ScaleX).set(FrameIndex{0}, 1.0f);
    AUREA_CHECK(!set.has_animation());   // um keyframe só não é animação

    set.get_or_create(TrackProperty::ScaleX).set(FrameIndex{10}, 2.0f);
    AUREA_CHECK(set.has_animation());
}

AUREA_TEST(Track, FlatBezierTimeHandlesDoNotSnapNearEndpoints) {
    Track track;
    track.set(FrameIndex{0}, 0.0f, Interpolation::Bezier);
    track.set(FrameIndex{1000000}, 1.0f);
    for (const bool flatAtEnd : {false, true}) {
        const f32 control = flatAtEnd ? 1.0f : 0.0f;
        track.set_interpolation(FrameIndex{0}, Interpolation::Bezier,
                                control, 1.0f, control, 0.0f);
        // x=t^3 or x=1-(1-t)^3 has an independent analytic inverse.
        // These frames formerly snapped almost to the endpoint because the
        // x residual was small while the value residual exceeded 2 percent.
        for (const i64 frame : {1LL, 3LL, 10LL, 100LL, 999900LL, 999990LL, 999997LL, 999999LL}) {
            const f32 x = static_cast<f32>(static_cast<f64>(frame) / 1000000.0);
            const f64 t = flatAtEnd ? 1.0 - std::cbrt(1.0 - static_cast<f64>(x))
                                    : std::cbrt(static_cast<f64>(x));
            const f64 expected = 3.0 * t - 6.0 * t * t + 4.0 * t * t * t;
            AUREA_CHECK_NEAR(track.sample(FrameIndex{frame}), expected, 2e-6);
        }
    }
}

AUREA_TEST(Track, BezierRandomReverseSeekPreservesCurveAndOvershoot) {
    Track track;
    track.set(FrameIndex{0}, -30.0f, Interpolation::Bezier);
    track.set(FrameIndex{1000}, 70.0f, Interpolation::Hold);
    track.set(FrameIndex{1500}, 10.0f);
    const f32 handles[][4] = {
        {0.0f, 1.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 0.0f},
        {1.0f, -2.0f, 0.0f, 3.0f}, {0.8f, 2.0f, 0.2f, 2.0f},
        {0.42f, 0.0f, 0.58f, 1.0f}, {0.1f, -1.0f, 0.9f, -1.0f}
    };
    auto bezier = [](f64 t, f64 a, f64 b) {
        return 3.0 * (1.0 - t) * (1.0 - t) * t * a +
               3.0 * (1.0 - t) * t * t * b + t * t * t;
    };
    for (const auto& h : handles) {
        track.set_interpolation(FrameIndex{0}, Interpolation::Bezier, h[0], h[1], h[2], h[3]);
        for (i64 order = 0; order <= 1500; ++order) {
            // Coprime permutation visits every frame, repeatedly crossing
            // interpolation segments in both directions (scrubbing/export).
            const i64 frame = (order * 997) % 1501;
            f64 expected = frame == 1500 ? 10.0 : 70.0;
            if (frame < 1000) {
                const f32 x = static_cast<f32>(static_cast<f64>(frame) / 1000.0);
                f64 lo = 0.0, hi = 1.0;
                for (int iteration = 0; iteration < 60; ++iteration) {
                    const f64 mid = (lo + hi) * 0.5;
                    const f64 value = bezier(mid, h[0], h[2]);
                    if (value == x) { lo = hi = mid; break; }
                    if (value < x) lo = mid; else hi = mid;
                }
                expected = -30.0 + 100.0 * bezier((lo + hi) * 0.5, h[1], h[3]);
            }
            AUREA_CHECK_NEAR(track.sample(FrameIndex{frame}), expected, 3e-5);
        }
    }
}

AUREA_TEST(Track, ConfigurableBounceHasContinuousLandingsAndReversesExactly) {
    Track track; track.set(FrameIndex{0},0); track.set(FrameIndex{1000},1);
    track.set_interpolation(FrameIndex{0},Interpolation::Bounce,3.f/8,.5f,1,-10);
    AUREA_CHECK_NEAR(track.keys[0].by2,-10,1e-6);
    const auto value = [](float t,int count,float strength,bool reverse=false) {
        return apply_easing(Interpolation::Bounce,t,count/8.f,strength,reverse?0.f:1.f,-10);
    };
    AUREA_CHECK_NEAR(value(1.f/2.75f,3,.5f),1,1e-5);
    AUREA_CHECK_NEAR(value(1.5f/2.75f,3,.5f),.75f,1e-5);
    for (int count=1;count<=8;++count) for(float strength:{.1f,.5f,.9f}) {
        float prev=0;
        for(int i=0;i<=10000;++i) {
            const float t=i/10000.f, v=value(t,count,strength);
            AUREA_CHECK(v>=0 && v<=1.000001f);
            AUREA_CHECK_NEAR(v,1-value(1-t,count,strength,true),1e-5);
            AUREA_CHECK(std::fabs(v-prev)<.02f); prev=v;
        }
        AUREA_CHECK_NEAR(value(0,count,strength),0,1e-6);
        AUREA_CHECK_NEAR(value(1,count,strength),1,1e-6);
    }
}

AUREA_TEST(Track, BounceElasticAndFourStepsHaveRealDistinctMotion) {
    static_assert(static_cast<u8>(Interpolation::CustomCurve) == 6);
    static_assert(static_cast<u8>(Interpolation::Bounce) == 7);
    static_assert(static_cast<u8>(Interpolation::Steps) == 9);
    Track t; t.set(FrameIndex{0}, 10.f); t.set(FrameIndex{1000}, 110.f);
    for (auto mode : {Interpolation::Bounce, Interpolation::Elastic, Interpolation::Steps}) {
        t.set_interpolation(FrameIndex{0}, mode, .33f, 0.f, .67f, 1.f);
        AUREA_CHECK_NEAR(t.sample(FrameIndex{0}), 10.f, 1e-6);
        AUREA_CHECK_NEAR(t.sample(FrameIndex{1000}), 110.f, 1e-6);
        for (int frame = 0; frame <= 1000; ++frame)
            AUREA_CHECK(std::isfinite(t.sample(FrameIndex{frame})));
        if (mode == Interpolation::Bounce) {
            AUREA_CHECK_NEAR(t.sample(FrameIndex{500}), 110.f, 1e-4);
            AUREA_CHECK_NEAR(t.sample(FrameIndex{625}), 85.f, 1e-4);
            AUREA_CHECK(t.sample(FrameIndex{825}) > t.sample(FrameIndex{625}));
        } else if (mode == Interpolation::Elastic) {
            AUREA_CHECK(t.sample(FrameIndex{160}) > 140.f);
            AUREA_CHECK(t.sample(FrameIndex{330}) < 100.f);
        } else {
            AUREA_CHECK_NEAR(t.sample(FrameIndex{249}), 10.f, 1e-6);
            AUREA_CHECK_NEAR(t.sample(FrameIndex{250}), 35.f, 1e-6);
            AUREA_CHECK_NEAR(t.sample(FrameIndex{749}), 60.f, 1e-6);
            AUREA_CHECK_NEAR(t.sample(FrameIndex{750}), 85.f, 1e-6);
        }
    }
}

// Força da bézier (easePower, como no app antigo): ×1 é a bézier de sempre;
// ×2/×3 aplicam a MESMA curva de novo sobre o resultado, sem mexer nas alças.
AUREA_TEST(Track, BezierPowerRepeatsTheSameCurveOnItsOwnResult) {
    Track t; t.set(FrameIndex{0}, 0.f); t.set(FrameIndex{100}, 200.f);
    t.set_interpolation(FrameIndex{0}, Interpolation::Bezier, .42f, 0.f, .58f, 1.f);
    AUREA_CHECK_EQ(static_cast<u32>(t.keys[0].easePower), 1u);
    for (int f = 0; f <= 100; f += 5) {
        const f32 u = static_cast<f32>(f) / 100.f;
        // Força 1: exatamente a conta anterior ao campo (projetos antigos não mudam).
        AUREA_CHECK_EQ(t.sample(FrameIndex{f}), lerpf(0.f, 200.f, cubic_bezier(.42f, 0.f, .58f, 1.f, u)));
    }
    t.set_interpolation(FrameIndex{0}, Interpolation::Bezier, .42f, 0.f, .58f, 1.f, 2);
    AUREA_CHECK_EQ(static_cast<u32>(t.keys[0].easePower), 2u);
    const f32 once = cubic_bezier(.42f, 0.f, .58f, 1.f, .25f);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{25}), 200.f * cubic_bezier(.42f, 0.f, .58f, 1.f, once), 1e-4);
    AUREA_CHECK(t.sample(FrameIndex{25}) < 200.f * once);          // acentua o ease-in
    AUREA_CHECK_NEAR(t.sample(FrameIndex{100}), 200.f, 1e-6);       // as pontas não mudam
    // 0 = mantém a força; mudar só a curva não zera o ×2.
    t.set_interpolation(FrameIndex{0}, Interpolation::Bezier, .1f, .9f, .2f, 1.f, 0);
    AUREA_CHECK_EQ(static_cast<u32>(t.keys[0].easePower), 2u);
    // Fora da faixa é presa a 1..3; nomeados ignoram a força.
    t.set_interpolation(FrameIndex{0}, Interpolation::Bezier, .42f, 0.f, .58f, 1.f, 9);
    AUREA_CHECK_EQ(static_cast<u32>(t.keys[0].easePower), 3u);
    t.set_interpolation(FrameIndex{0}, Interpolation::EaseIn, 0.f, 0.f, 1.f, 1.f);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{50}), 50.f, 1e-4);
    static_assert(sizeof(Keyframe) == 48);
}


// -----------------------------------------------------------------------------
// Curvas com parâmetros (pedido de beta: "aquele tipo de curva que passa do
// ponto e balança"): Overshoot, Elástico configurável e Quique. Os parâmetros
// vão nos floats da bézier com o marcador kEaseParamMarker em by2.
// -----------------------------------------------------------------------------
namespace {
Keyframe param_key(Interpolation kind, f32 a, f32 b, bool reverse = false) {
    Keyframe k;
    k.interp = kind;
    k.bx1 = a; k.by1 = b; k.bx2 = reverse ? 0.0f : 1.0f; k.by2 = kEaseParamMarker;
    return k;
}
} // namespace

AUREA_TEST(Easing, OvershootPassesTheEndAndLandsExactly) {
    static_assert(static_cast<u8>(Interpolation::Overshoot) == 10, "valor gravado no projeto");
    static_assert(static_cast<u8>(Interpolation::Random) == 14, "0.4.6: as curvas novas entram depois do Overshoot");
    for (f32 amount : {0.0f, 0.1f, kOvershootDefaultAmount, 0.6f, 1.0f}) {
        const Keyframe k = param_key(Interpolation::Overshoot, amount, 0.0f);
        AUREA_CHECK_EQ(keyframe_ease(k, 0.0f), 0.0f);
        AUREA_CHECK_EQ(keyframe_ease(k, 1.0f), 1.0f);
        f32 peak = 0.0f, low = 1.0f;
        for (int i = 0; i <= 1000; ++i) {
            const f32 v = keyframe_ease(k, i / 1000.0f);
            AUREA_CHECK(std::isfinite(v));
            peak = std::max(peak, v); low = std::min(low, v);
        }
        AUREA_CHECK(low >= 0.0f);                 // o overshoot "de saída" não recua no começo
        if (amount == 0.0f) AUREA_CHECK(peak <= 1.0f + 1e-6f);   // s = 0: cúbica sem passar
        else AUREA_CHECK(peak > 1.0f);            // passa do fim — é a graça
    }
    // O padrão é o clássico s = 1,70158: ≈ 10 % além do fim.
    f32 peak = 0.0f;
    for (int i = 0; i <= 4000; ++i) peak = std::max(peak, keyframe_ease(param_key(Interpolation::Overshoot, kOvershootDefaultAmount, 0), i / 4000.0f));
    AUREA_CHECK_NEAR(peak, 1.1f, 0.002f);
    // Mais quantidade, mais longe.
    f32 small = 0, big = 0;
    for (int i = 0; i <= 1000; ++i) {
        small = std::max(small, keyframe_ease(param_key(Interpolation::Overshoot, 0.2f, 0), i / 1000.0f));
        big = std::max(big, keyframe_ease(param_key(Interpolation::Overshoot, 0.8f, 0), i / 1000.0f));
    }
    AUREA_CHECK(big > small);
    // Sem o marcador (escolhida por um caminho que não grava parâmetros): o padrão.
    Keyframe plain; plain.interp = Interpolation::Overshoot;
    AUREA_CHECK_EQ(keyframe_ease(plain, 0.4f), keyframe_ease(param_key(Interpolation::Overshoot, kOvershootDefaultAmount, 0), 0.4f));
    // Invertida = antecipação: recua abaixo de 0 antes de partir, espelho exato.
    const Keyframe in = param_key(Interpolation::Overshoot, 0.5f, 0, true);
    const Keyframe out = param_key(Interpolation::Overshoot, 0.5f, 0, false);
    f32 dip = 1.0f;
    for (int i = 0; i <= 1000; ++i) {
        const f32 t = i / 1000.0f;
        AUREA_CHECK_NEAR(keyframe_ease(in, t), 1.0f - keyframe_ease(out, 1.0f - t), 1e-5);
        dip = std::min(dip, keyframe_ease(in, t));
    }
    AUREA_CHECK(dip < 0.0f);
}

// A alça do gráfico desliza: um passo pequeno na quantidade muda pouco a curva
// (antes ela pulava de um em um), e todo valor começa em 0 e pousa em 1.
AUREA_TEST(Easing, CountsSlideWithoutJumpsAndLandOnTheEnd) {
    struct Kind { Interpolation kind; f32 scale, lo, hi, b, c; };
    for (const Kind& k : {Kind{Interpolation::Elastic, 8.0f, 1.0f, 8.0f, 0.05f, 1.0f}, Kind{Interpolation::Bounce, 8.0f, 1.0f, 8.0f, 0.8f, 1.0f},
                          Kind{Interpolation::Wave, 15.0f, 0.0f, 15.0f, 1.0f, 0.0f}, Kind{Interpolation::BounceLoop, 15.0f, 0.0f, 15.0f, 1.0f, 0.0f},
                          Kind{Interpolation::BounceDecay, 15.0f, 0.0f, 15.0f, 1.0f, 0.35f}}) {
        constexpr int kTimes = 200;
        std::vector<f32> before;
        f32 worst = 0.0f, end = 0.0f;
        for (f32 n = k.lo; n <= k.hi + 1e-4f; n += 0.01f) {
            std::vector<f32> now;
            for (int i = 0; i <= kTimes; ++i) now.push_back(apply_easing(k.kind, i / f32(kTimes), n / k.scale, k.b, k.c, kEaseParamMarker));
            AUREA_CHECK(now.front() == 0.0f && now.back() == 1.0f);
            end = std::max(end, std::fabs(apply_easing(k.kind, 0.99999f, n / k.scale, k.b, k.c, kEaseParamMarker) - 1.0f));
            for (usize i = 0; i < before.size(); ++i) worst = std::max(worst, std::fabs(now[i] - before[i]));
            before = now;
        }
        AUREA_CHECK(worst < 0.1f);
        AUREA_CHECK(end < 0.01f);
    }
}

AUREA_TEST(Easing, ElasticOscillatesDampsAndSettlesOnTheEnd) {
    // O padrão com parâmetros é a curva elástica de sempre (3 ciclos, k 6).
    Keyframe legacy; legacy.interp = Interpolation::Elastic;
    const Keyframe def = param_key(Interpolation::Elastic, kElasticDefaultCycles, kElasticDefaultDamping);
    for (int i = 0; i <= 200; ++i) AUREA_CHECK_NEAR(keyframe_ease(def, i / 200.0f), keyframe_ease(legacy, i / 200.0f), 1e-5);
    for (int cycles = 1; cycles <= 8; ++cycles) {
        for (f32 damping : {0.0f, 0.25f, 0.6f, 1.0f}) {
            const Keyframe k = param_key(Interpolation::Elastic, cycles / 8.0f, damping);
            AUREA_CHECK_EQ(keyframe_ease(k, 0.0f), 0.0f);
            AUREA_CHECK_EQ(keyframe_ease(k, 1.0f), 1.0f);
            // Passa do valor final e volta várias vezes; cada ida além de 1 é
            // menor que a anterior além de 1, e cada volta aquém, menor que a
            // anterior aquém: a mola perde energia (o lado de cima e o de baixo
            // não são simétricos com pouco amortecimento — o pouso é forçado em 1).
            int crossings = 0;
            f32 prev = -1.0f, extreme = 0.0f, lastAbove = 1e9f, lastBelow = 1e9f;
            bool decreasing = true;
            for (int i = 1; i < 8000; ++i) {
                const f32 d = keyframe_ease(k, i / 8000.0f) - 1.0f;
                AUREA_CHECK(std::isfinite(d));
                if ((prev < 0.0f && d >= 0.0f) || (prev > 0.0f && d <= 0.0f)) {
                    if (crossings > 0) {
                        f32& last = prev > 0.0f ? lastAbove : lastBelow;
                        if (extreme > last + 1e-5f) decreasing = false;
                        last = extreme;
                    }
                    ++crossings;
                    extreme = 0.0f;
                }
                extreme = std::max(extreme, std::fabs(d));
                prev = d;
            }
            AUREA_CHECK(crossings >= cycles);
            AUREA_CHECK(decreasing);
        }
    }
    // Passa do fim (é a mola) e, no padrão, assenta: perto do fim já está em 1.
    f32 peak = 0.0f;
    for (int i = 0; i <= 1000; ++i) peak = std::max(peak, keyframe_ease(def, i / 1000.0f));
    AUREA_CHECK(peak > 1.2f);
    for (int i = 900; i <= 1000; ++i) AUREA_CHECK(std::fabs(keyframe_ease(def, i / 1000.0f) - 1.0f) < 0.01f);
    // Mais amortecimento = assenta antes.
    auto tail = [](f32 damping) {
        f32 m = 0.0f;
        for (int i = 500; i <= 1000; ++i) m = std::max(m, std::fabs(keyframe_ease(param_key(Interpolation::Elastic, 0.5f, damping), i / 1000.0f) - 1.0f));
        return m;
    };
    AUREA_CHECK(tail(0.8f) < tail(0.1f));
    // Invertida: o espelho exato.
    const Keyframe rev = param_key(Interpolation::Elastic, 0.5f, 0.3f, true);
    const Keyframe fwd = param_key(Interpolation::Elastic, 0.5f, 0.3f, false);
    for (int i = 0; i <= 500; ++i) AUREA_CHECK_NEAR(keyframe_ease(rev, i / 500.0f), 1.0f - keyframe_ease(fwd, 1.0f - i / 500.0f), 1e-5);
}

AUREA_TEST(Easing, BounceNeverPassesTheEnd) {
    Keyframe legacy; legacy.interp = Interpolation::Bounce;
    for (int count = 1; count <= 8; ++count) for (f32 r : {0.1f, 0.5f, 0.9f}) for (bool reverse : {false, true}) {
        const Keyframe k = param_key(Interpolation::Bounce, count / 8.0f, r, reverse);
        AUREA_CHECK_EQ(keyframe_ease(k, 0.0f), 0.0f);
        AUREA_CHECK_EQ(keyframe_ease(k, 1.0f), 1.0f);
        for (int i = 0; i <= 2000; ++i) {
            const f32 v = keyframe_ease(k, i / 2000.0f);
            AUREA_CHECK(v <= 1.0f + 1e-6f && v >= -1e-6f);
        }
    }
    for (int i = 0; i <= 2000; ++i) AUREA_CHECK(keyframe_ease(legacy, i / 2000.0f) <= 1.0f + 1e-6f);
}

AUREA_TEST(Easing, ParametricCurvesAreDeterministicForAnyFractionalTime) {
    const Keyframe kinds[] = {param_key(Interpolation::Overshoot, 0.7f, 0), param_key(Interpolation::Elastic, 0.6f, 0.4f),
                              param_key(Interpolation::Bounce, 0.5f, 0.6f)};
    for (const Keyframe& k : kinds) {
        for (int i = 0; i <= 997; ++i) {
            const f32 t = i / 997.0f;            // frações quaisquer, não só frames inteiros
            const f32 a = keyframe_ease(k, t), b = keyframe_ease(k, t);
            AUREA_CHECK(std::memcmp(&a, &b, sizeof a) == 0);
        }
        // Fora de 0..1 (tempo antes/depois do trecho) as pontas valem.
        AUREA_CHECK_EQ(keyframe_ease(k, -0.5f), 0.0f);
        AUREA_CHECK_EQ(keyframe_ease(k, 1.5f), 1.0f);
    }
    // Na track: o valor sai da faixa [início, fim] entre as marcas e as pontas são exatas.
    Track t; t.set(FrameIndex{0}, 100.f); t.set(FrameIndex{60}, 200.f);
    t.set_interpolation(FrameIndex{0}, Interpolation::Overshoot, 0.6f, 0.0f, 1.0f, kEaseParamMarker);
    AUREA_CHECK(t.keys[0].interp == Interpolation::Overshoot && t.keys[0].by2 == kEaseParamMarker && t.keys[0].bx1 == 0.6f);
    AUREA_CHECK_EQ(t.sample(FrameIndex{0}), 100.f);
    AUREA_CHECK_EQ(t.sample(FrameIndex{60}), 200.f);
    f32 top = 0.f;
    for (int f = 0; f <= 60; ++f) top = std::max(top, t.sample(FrameIndex{f}));
    AUREA_CHECK(top > 200.f);
    t.set_interpolation(FrameIndex{0}, Interpolation::Elastic, 0.5f, 0.1f, 1.0f, kEaseParamMarker);
    AUREA_CHECK(t.keys[0].bx1 == 0.5f && t.keys[0].by1 == 0.1f);   // os parâmetros são gravados
}

AUREA_TEST(Easing, EngineSamplesAreTheEvaluatedCurve) {
    // O gráfico da UI desenha `sample_keyframe_ease`: igual ao avaliador, ponto a ponto.
    const Keyframe kinds[] = {param_key(Interpolation::Overshoot, 0.4f, 0), param_key(Interpolation::Elastic, 0.3f, 0.2f),
                              param_key(Interpolation::Bounce, 0.375f, 0.5f)};
    f32 samples[257];
    for (const Keyframe& k : kinds) {
        AUREA_CHECK_EQ(sample_keyframe_ease(k, samples, 257), 257u);
        for (u32 i = 0; i < 257; ++i) AUREA_CHECK_EQ(samples[i], keyframe_ease(k, static_cast<f32>(i) / 256.0f));
    }
    Keyframe hold; hold.interp = Interpolation::Hold;
    AUREA_CHECK_EQ(sample_keyframe_ease(hold, samples, 9), 9u);
    AUREA_CHECK_EQ(samples[7], 0.0f);
    AUREA_CHECK_EQ(samples[8], 1.0f);                 // chega no próximo keyframe
    AUREA_CHECK_EQ(sample_keyframe_ease(hold, samples, 1), 0u);
    AUREA_CHECK_EQ(sample_keyframe_ease(hold, nullptr, 9), 0u);
}

AUREA_TEST(Easing, MirrorIsExactForParametricCurves) {
    for (Interpolation kind : {Interpolation::Overshoot, Interpolation::Elastic}) {
        Keyframe plain; plain.interp = kind;          // sem parâmetros gravados
        Keyframe mirrored = plain;
        AUREA_CHECK(mirror_parametric_ease(mirrored));
        for (int i = 0; i <= 400; ++i) {
            const f32 t = i / 400.0f;
            AUREA_CHECK_NEAR(keyframe_ease(mirrored, t), 1.0f - keyframe_ease(plain, 1.0f - t), 1e-5);
        }
        AUREA_CHECK(mirror_parametric_ease(mirrored));  // espelhar duas vezes volta
        for (int i = 0; i <= 400; ++i) AUREA_CHECK_NEAR(keyframe_ease(mirrored, i / 400.0f), keyframe_ease(plain, i / 400.0f), 1e-5);
    }
    Keyframe oldBounce; oldBounce.interp = Interpolation::Bounce;
    AUREA_CHECK(!mirror_parametric_ease(oldBounce));
    Keyframe bez; bez.interp = Interpolation::Bezier;
    AUREA_CHECK(!mirror_parametric_ease(bez));
}

// 0.4.6: curvas de repetição e aleatórias (Degraus configurável, Repetir, Vai e
// volta, Onda, Aleatório). Todas partem de 0 e pousam EXATAMENTE em 1.
AUREA_TEST(Easing, CycleCurvesStartAtZeroLandOnOneAndRespectTheirParameters) {
    const Interpolation kinds[] = {Interpolation::Steps, Interpolation::Repeat, Interpolation::PingPong,
                                   Interpolation::Wave, Interpolation::Random, Interpolation::Cyclic};
    for (Interpolation k : kinds) {
        for (f32 a : {0.0f, 0.3f, 1.0f}) {
            AUREA_CHECK(apply_easing(k, 0.0f, a, 0.5f, 0.2f, kEaseParamMarker) == 0.0f);
            AUREA_CHECK(apply_easing(k, 1.0f, a, 0.5f, 0.2f, kEaseParamMarker) == 1.0f);
        }
        // Sem o marcador (projeto antigo / caminho sem parâmetros): os padrões.
        AUREA_CHECK(apply_easing(k, 1.0f, 0.42f, 0.0f, 0.58f, 1.0f) == 1.0f);
    }
    // Degraus: 4 degraus sem marcador (como antes); 8 degraus com A = 6/30.
    AUREA_CHECK_NEAR(apply_easing(Interpolation::Steps, 0.3f, 0.42f, 0.0f, 0.58f, 1.0f), 0.25f, 1e-6f);
    AUREA_CHECK_NEAR(apply_easing(Interpolation::Steps, 0.3f, 6.0f / 30.0f, 0.0f, 0.0f, kEaseParamMarker), 0.25f, 1e-6f);
    AUREA_CHECK_NEAR(apply_easing(Interpolation::Steps, 0.2f, 6.0f / 30.0f, 0.0f, 0.0f, kEaseParamMarker), 0.125f, 1e-6f);
    // Repetir 2×: no meio volta ao começo.
    AUREA_CHECK_NEAR(apply_easing(Interpolation::Repeat, 0.25f, 1.0f / 15.0f, 0.0f, 0.0f, kEaseParamMarker), 0.5f, 1e-5f);
    AUREA_CHECK_NEAR(apply_easing(Interpolation::Repeat, 0.55f, 1.0f / 15.0f, 0.0f, 0.0f, kEaseParamMarker), 0.1f, 1e-5f);
    // Vai e volta 3 meias-voltas: em 1/3 está no topo, em 2/3 no chão.
    AUREA_CHECK_NEAR(apply_easing(Interpolation::PingPong, 1.0f / 3.0f, 1.0f / 8.0f, 0.0f, 0.0f, kEaseParamMarker), 1.0f, 1e-4f);
    AUREA_CHECK_NEAR(apply_easing(Interpolation::PingPong, 2.0f / 3.0f, 1.0f / 8.0f, 0.0f, 0.0f, kEaseParamMarker), 0.0f, 1e-4f);
    // Onda sem amplitude = linear.
    AUREA_CHECK_NEAR(apply_easing(Interpolation::Wave, 0.37f, 0.5f, 0.0f, 0.0f, kEaseParamMarker), 0.37f, 1e-6f);
    const auto cyclic = [](f32 t) { return apply_easing(Interpolation::Cyclic, t, 1.f / 8.f, 0, 0, kEaseParamMarker); };
    AUREA_CHECK_NEAR(cyclic(1.f / 3.f), 1.f, 1e-6f);
    AUREA_CHECK_NEAR(cyclic(2.f / 3.f), 0.f, 1e-6f);
    AUREA_CHECK_NEAR(cyclic(1.f / 3.f - 0.001f), cyclic(1.f / 3.f + 0.001f), 1e-6f);
    AUREA_CHECK(cyclic(0.001f) < 0.0001f);
    // Aleatório: determinístico, dentro de [0,1], e a semente muda o desenho.
    const f32 r1 = apply_easing(Interpolation::Random, 0.4f, 0.2f, 0.0f, 0.1f, kEaseParamMarker);
    AUREA_CHECK(r1 == apply_easing(Interpolation::Random, 0.4f, 0.2f, 0.0f, 0.1f, kEaseParamMarker));
    AUREA_CHECK(r1 >= 0.0f && r1 <= 1.0f);
    bool differs = false;
    for (int i = 1; i < 10; ++i)
        differs |= apply_easing(Interpolation::Random, i / 10.0f, 0.2f, 0.0f, 0.1f, kEaseParamMarker)
                != apply_easing(Interpolation::Random, i / 10.0f, 0.2f, 0.0f, 0.9f, kEaseParamMarker);
    AUREA_CHECK(differs);
    // O espelho por parâmetro continua só nas curvas de mola/repique.
    Keyframe k; k.interp = Interpolation::Repeat; k.by2 = kEaseParamMarker;
    AUREA_CHECK(!mirror_parametric_ease(k));
}

AUREA_TEST(Easing, RepeatKeepsLegacyLinearCyclesAndExactBoundaries) {
    const auto repeat = [](f32 t, f32 count, f32 in, f32 out, f32 marker = kEaseParamMarker) {
        return apply_easing(Interpolation::Repeat, t, count, in, out, marker);
    };
    for (int count = 1; count <= 16; ++count) {
        for (int i = 1; i < 64; ++i) {
            const f32 progress = i / 64.0f;
            const f32 p = progress * static_cast<f32>(count);
            AUREA_CHECK_EQ(repeat(progress, (count - 1) / 15.0f, 0.0f, 0.0f), p - std::floor(p));
            const f32 legacy = progress * 3.0f;
            AUREA_CHECK_EQ(repeat(progress, 1.0f, 0.7f, 0.9f, 1.0f), legacy - std::floor(legacy));
        }
    }
    constexpr f32 fourCycles = 3.0f / 15.0f;
    for (f32 progress : {0.0f, 0.25f, 0.5f, 0.75f})
        AUREA_CHECK_EQ(repeat(progress, fourCycles, 1.0f, 1.0f), 0.0f);
    AUREA_CHECK_EQ(repeat(1.0f, fourCycles, 1.0f, 1.0f), 1.0f);
    AUREA_CHECK(repeat(0.249f, fourCycles, 1.0f, 1.0f) > 0.99f);
    AUREA_CHECK(repeat(0.251f, fourCycles, 1.0f, 1.0f) < 0.01f);
}

AUREA_TEST(Easing, RepeatSmoothsEachCycleWithIndependentMonotoneEndpoints) {
    const auto repeat = [](f32 phase, f32 in, f32 out) {
        return apply_easing(Interpolation::Repeat, phase, 0.0f, in, out, kEaseParamMarker);
    };
    AUREA_CHECK_EQ(repeat(0.25f, 1.0f, 0.0f), 0.109375f);
    AUREA_CHECK_EQ(repeat(0.25f, 0.0f, 1.0f), 0.296875f);
    AUREA_CHECK_EQ(repeat(0.25f, 1.0f, 1.0f), 0.15625f);
    AUREA_CHECK_EQ(repeat(0.25f, 2.0f, -1.0f), 0.109375f);
    for (f32 in : {0.0f, 0.3f, 1.0f}) {
        for (f32 out : {0.0f, 0.7f, 1.0f}) {
            constexpr f32 delta = 1.0f / 1024.0f;
            AUREA_CHECK_NEAR(repeat(delta, in, out) / delta, 1.0f - in, 0.004f);
            AUREA_CHECK_NEAR((1.0f - repeat(1.0f - delta, in, out)) / delta, 1.0f - out, 0.004f);
            f32 previous = 0.0f;
            for (int i = 1; i <= 64; ++i) {
                const f32 current = repeat(i / 64.0f, in, out);
                AUREA_CHECK(current >= previous && current <= 1.0f);
                previous = current;
            }
        }
    }
}

AUREA_TEST(Track, RepeatUsesTheSameEaseAfterEveryReset) {
    Track track;
    track.set(FrameIndex{10}, 20.0f);
    track.set(FrameIndex{42}, 60.0f);
    track.set_interpolation(FrameIndex{10}, Interpolation::Repeat, 1.0f / 15.0f, 1.0f, 0.0f, kEaseParamMarker);
    AUREA_CHECK_EQ(track.sample(FrameIndex{14}), 24.375f);
    AUREA_CHECK_EQ(track.sample(FrameIndex{26}), 20.0f);
    AUREA_CHECK_EQ(track.sample(FrameIndex{30}), 24.375f);
    AUREA_CHECK_EQ(track.sample(FrameIndex{42}), 60.0f);
}

// 1.1.5: Cíclica com pico, duração do ciclo, decaimento e pontas.
AUREA_TEST(Easing, CyclicHandlesKeepTheOldCurveAndShapeTheNewOne) {
    const auto shape = [](f32 t, f32 count, f32 peak, f32 decay, f32 sharp) {
        return apply_easing(Interpolation::Cyclic, t, count / 8.0f, peak, cyclic_pack(decay, sharp), kEaseParamMarker);
    };
    // O ponto de partida das alças é a própria curva antiga.
    for (int c = 0; c <= 8; ++c)
        for (int i = 0; i <= 64; ++i) {
            const f32 t = static_cast<f32>(i) / 64.0f;
            AUREA_CHECK_NEAR(shape(t, static_cast<f32>(c), 0.5f, 0.0f, 0.0f),
                             apply_easing(Interpolation::Cyclic, t, static_cast<f32>(c) / 8.0f, 0.0f, 0.0f, kEaseParamMarker), 2e-4f);
        }
    // c = 1,5: cada ciclo dura meio trecho. O pico fica onde a alça manda.
    AUREA_CHECK_NEAR(shape(0.1f, 1.5f, 0.2f, 0.0f, 0.0f), 1.0f, 1e-4f);
    AUREA_CHECK_NEAR(shape(0.5001f, 1.5f, 0.2f, 0.0f, 0.0f), 0.0f, 1e-4f);
    // Pontas retas: metade da subida no meio do caminho do tempo.
    AUREA_CHECK_NEAR(shape(0.025f, 1.5f, 0.2f, 0.0f, 1.0f), 0.25f, 1e-3f);
    // Decaimento: o vale sobe com o tempo e, em 100 %, a curva pousa em 1 sem salto.
    AUREA_CHECK_NEAR(shape(0.5f, 1.5f, 0.2f, 0.6f, 0.0f), 0.3f, 1e-3f);
    AUREA_CHECK_NEAR(shape(0.999f, 1.3f, 0.2f, 1.0f, 0.5f), 1.0f, 2e-3f);
    AUREA_CHECK(shape(0.0f, 1.3f, 0.2f, 1.0f, 0.5f) == 0.0f && shape(1.0f, 1.3f, 0.2f, 0.0f, 0.5f) == 1.0f);
}

// 0.4.6: texto dinâmico — contador e timecode a cada quadro.
#include "aurea/text/TextAnimator.hpp"
#include "aurea/timeline/Layer.hpp"
AUREA_TEST(TextDynamic, CounterAndTimecodeTokensFollowTheFrame) {
    TextData t;
    t.dynamic = true;
    t.content = "{#} pts · {tc}";
    t.counterFrom = 0.0; t.counterTo = 1000.0;
    AUREA_CHECK_EQ(text::expand_dynamic(t, 0.0, 11.0, 0.0, 30.0), std::string("0 pts · 00:00:00:00"));
    AUREA_CHECK_EQ(text::expand_dynamic(t, 10.0, 11.0, 95.0, 30.0), std::string("1.000 pts · 00:00:03:05"));
    t.content = "{#}"; t.counterTo = 1.5; t.counterDecimals = 2;
    AUREA_CHECK_EQ(text::expand_dynamic(t, 5.0, 11.0, 5.0, 30.0), std::string("0,75"));
    // 1.1.5: a curva do contador com alças próprias e com parâmetros.
    t.counterFrom = 0.0; t.counterTo = 100.0; t.counterDecimals = 0;
    t.counterEase = static_cast<u8>(Interpolation::Bezier);
    t.counterCurve = Vec4{0.0f, 1.0f, 0.0f, 1.0f};
    const std::string fast = text::expand_dynamic(t, 2.0, 11.0, 2.0, 30.0);
    AUREA_CHECK_EQ(fast, text::format_counter(100.0 * cubic_bezier(0.0f, 1.0f, 0.0f, 1.0f, 0.2f), 0, true));
    t.counterEase = static_cast<u8>(Interpolation::Cyclic);
    t.counterCurve = Vec4{1.0f / 8.0f, 0.0f, 0.0f, kEaseParamMarker};
    AUREA_CHECK_EQ(text::expand_dynamic(t, 5.0, 16.0, 5.0, 30.0), std::string("100"));
    t.content = "{t} / {f}";
    AUREA_CHECK_EQ(text::expand_dynamic(t, 0.0, 11.0, 3725.0, 25.0), std::string("2:29 / 3725"));
    // Desligado: as marcas ficam como foram digitadas.
    t.dynamic = false;
    AUREA_CHECK_EQ(text::expand_dynamic(t, 0.0, 11.0, 3725.0, 25.0), std::string("{t} / {f}"));
    AUREA_CHECK_EQ(text::format_counter(-0.001, 2, true), std::string("0,00"));
    AUREA_CHECK_EQ(text::format_counter(-1234567.5, 1, true), std::string("-1.234.567,5"));
    AUREA_CHECK_EQ(text::format_counter(1234567, 0, false), std::string("1234567"));
}

// 0.4.6: caminho de movimento curvo (bézier espacial da posição).
#include "aurea/timeline/SpatialPath.hpp"
AUREA_TEST(SpatialPath, TangentsBendThePathAndKeepTheKeyframesExact) {
    TrackSet tracks;
    Track& x = tracks.get_or_create(TrackProperty::PositionX);
    Track& y = tracks.get_or_create(TrackProperty::PositionY);
    (void)x.set(FrameIndex{0}, 0.0f, Interpolation::Linear);
    (void)x.set(FrameIndex{20}, 200.0f, Interpolation::Linear);
    (void)y.set(FrameIndex{0}, 100.0f, Interpolation::Linear);
    (void)y.set(FrameIndex{20}, 100.0f, Interpolation::Linear);
    std::vector<SpatialTangent> tangents;
    Vec3 p{};
    // Sem tangentes: falso (a posição de sempre, reta).
    AUREA_CHECK(!spatial_position(tracks, tangents, Vec3{0, 0, 0}, 10.0, p));
    // Alças para cima nas duas pontas: o meio do caminho sobe (Y para baixo = menor).
    tangents.push_back(SpatialTangent{0, Vec3{0, 0, 0}, Vec3{0, -120, 0}});
    tangents.push_back(SpatialTangent{20, Vec3{0, -120, 0}, Vec3{0, 0, 0}});
    AUREA_CHECK(spatial_position(tracks, tangents, Vec3{0, 0, 0}, 10.0, p));
    AUREA_CHECK_NEAR(p.x, 100.0f, 1.0f);       // simétrico: o meio do arco fica no meio
    AUREA_CHECK(p.y < 20.0f);                   // 100 − 0,75·120 = 10 no topo do arco
    // Nos keyframes, exatamente os valores (a função devolve falso nas pontas).
    AUREA_CHECK(!spatial_position(tracks, tangents, Vec3{0, 0, 0}, 0.0, p));
    AUREA_CHECK(!spatial_position(tracks, tangents, Vec3{0, 0, 0}, 20.0, p));
    // Velocidade constante no arco: o quarto do tempo fica perto de um quarto do comprimento.
    Vec3 q{}, r{};
    AUREA_CHECK(spatial_position(tracks, tangents, Vec3{0, 0, 0}, 5.0, q));
    AUREA_CHECK(spatial_position(tracks, tangents, Vec3{0, 0, 0}, 15.0, r));
    AUREA_CHECK_NEAR(q.y, r.y, 0.5f);
    AUREA_CHECK_NEAR(q.x + r.x, 200.0f, 1.0f);
}

// =============================================================================
// Retorno suave do Repetir (fração de A, core/Math.hpp) e curva LIVRE
// (Interpolation::FreeCurve, animation/FreeEase.hpp).
// =============================================================================

AUREA_TEST(Easing, RepeatReturnIsPackedBelowTheCountAndOldValuesStayIdentical) {
    for (u32 count = 1; count <= 16; ++count) {
        // O A gravado antes do retorno (grade k/15) = retorno 0: dente de serra igual.
        const f32 a = static_cast<f32>(count - 1) / 15.0f;
        AUREA_CHECK_EQ(repeat_return_of(a), 0.0f);
        AUREA_CHECK_EQ(repeat_pack_count(count, 0.0f), a);
        for (f32 r : {0.25f, 0.5f, 1.0f}) {
            const f32 packed = repeat_pack_count(count, r);
            // As vezes continuam as mesmas para qualquer leitor (round(A·15)).
            AUREA_CHECK_EQ(static_cast<u32>(1.0f + std::round(saturate(packed) * 15.0f)), count);
            AUREA_CHECK_NEAR(repeat_return_of(packed), count > 1 ? r : 0.0f, 1e-3f);
        }
    }
    // A fora da grade (escrito à mão antes do retorno) continua no dente de serra.
    AUREA_CHECK_EQ(repeat_return_of(0.3f), 0.0f);
    for (int i = 1; i < 64; ++i) {
        const f32 t = i / 64.0f, p = t * 6.0f;
        AUREA_CHECK_EQ(apply_easing(Interpolation::Repeat, t, 0.3f, 0.0f, 0.0f, kEaseParamMarker), p - std::floor(p));
    }
}

AUREA_TEST(Easing, RepeatSmoothReturnHasNoVerticalDropAndKeepsExactEnds) {
    for (f32 r : {0.2f, 0.5f, 1.0f}) {
        for (f32 in : {0.0f, 0.6f, 1.0f}) {
            for (f32 out : {0.0f, 0.6f, 1.0f}) {
                const f32 a = repeat_pack_count(3, r);
                const auto f = [&](f32 t) { return apply_easing(Interpolation::Repeat, t, a, in, out, kEaseParamMarker); };
                AUREA_CHECK_EQ(f(0.0f), 0.0f);
                AUREA_CHECK_EQ(f(1.0f), 1.0f);
                // O dente de serra salta 1,0 na costura; o retorno suave nunca salta.
                f32 worst = 0.0f, lo = 0.0f, hi = 1.0f;
                for (int i = 1; i <= 4096; ++i) {
                    const f32 y0 = f((i - 1) / 4096.0f), y1 = f(i / 4096.0f);
                    worst = std::max(worst, std::fabs(y1 - y0));
                    lo = std::min(lo, y1); hi = std::max(hi, y1);
                }
                AUREA_CHECK(worst < 0.02f);
                // O S passa pouco de 0..1 (continua a velocidade da subida).
                AUREA_CHECK(lo > -0.25f && hi < 1.25f);
            }
        }
    }
    // Costura C1: a inclinação de cada lado do fim da 1ª subida é a mesma.
    const f32 a = repeat_pack_count(3, 1.0f);
    const auto f = [&](f32 t) { return apply_easing(Interpolation::Repeat, t, a, 0.0f, 0.0f, kEaseParamMarker); };
    const f32 rho = kRepeatReturnMaxShare, seam = (1.0f - rho) / (3.0f - rho), d = 1e-4f;
    const f32 left = (f(seam) - f(seam - d)) / d, right = (f(seam + d) - f(seam)) / d;
    AUREA_CHECK_NEAR(left, right, 0.1f);
    AUREA_CHECK_NEAR(left, (3.0f - rho) / (1.0f - rho), 0.1f);
}

// 1.1.5: Quique em loop / Quique decrescente. Um par de keyframes dá N saltos
// de MESMA duração que ocupam o trecho inteiro (usuário: "I want a looping
// bounce graph"): queda inicial (meio arco) + N arcos que tocam 1.
AUREA_TEST(Easing, BounceLoopBouncesAcrossTheWholeSegmentAndLandsExactly) {
    for (Interpolation kind : {Interpolation::BounceLoop, Interpolation::BounceDecay}) {
        AUREA_CHECK(ease_has_params(kind));
        AUREA_CHECK(!ease_has_mirror_param(kind));
        for (u32 n = 1; n <= kBounceLoopMaxCount; ++n) {
            const f32 a = bounce_loop_pack_count(n);
            AUREA_CHECK_EQ(bounce_loop_count(a), n);
            AUREA_CHECK_EQ(apply_easing(kind, 0.0f, a, 1.0f, 0.5f, kEaseParamMarker), 0.0f);
            AUREA_CHECK_EQ(apply_easing(kind, 1.0f, a, 1.0f, 0.5f, kEaseParamMarker), 1.0f);
            // Cada pouso (fim da queda e de cada arco) toca o valor final.
            const f32 len = static_cast<f32>(n) + 0.5f;
            for (u32 k = 0; k <= n; ++k)
                AUREA_CHECK_NEAR(apply_easing(kind, (static_cast<f32>(k) + 0.5f) / len, a, 1.0f, 0.5f, kEaseParamMarker), 1.0f, 1e-4f);
        }
        // Sem o marcador (MCP pelo nome, projeto escrito à mão): 6 saltos de altura total.
        AUREA_CHECK_EQ(apply_easing(kind, 1.0f, 0.33f, 0.0f, 0.67f, 1.0f), 1.0f);
        AUREA_CHECK_NEAR(apply_easing(kind, 0.5f / 6.5f, 0.33f, 0.0f, 0.67f, 1.0f), 1.0f, 1e-4f);
        AUREA_CHECK_NEAR(apply_easing(kind, 1.0f / 6.5f, 0.33f, 0.0f, 0.67f, 1.0f), 0.0f, 1e-4f);
        // Nunca sai da faixa 0..1 do trecho.
        for (int i = 0; i <= 512; ++i) {
            const f32 v = apply_easing(kind, i / 512.0f, 0.4f, 0.8f, 0.3f, kEaseParamMarker);
            AUREA_CHECK(v >= 0.0f && v <= 1.0f);
        }
    }
    // Loop: 4 saltos de altura 0,6 — todos os picos iguais, no meio de cada arco.
    const f32 a4 = bounce_loop_pack_count(4);
    for (u32 k = 0; k < 4; ++k) {
        const f32 peak = (static_cast<f32>(k) + 1.0f) / 4.5f;
        AUREA_CHECK_NEAR(apply_easing(Interpolation::BounceLoop, peak, a4, 0.6f, 0.0f, kEaseParamMarker), 0.4f, 1e-4f);
        // A curva é simétrica em cada arco (balística).
        AUREA_CHECK_NEAR(apply_easing(Interpolation::BounceLoop, peak - 0.03f, a4, 0.6f, 0.0f, kEaseParamMarker),
                         apply_easing(Interpolation::BounceLoop, peak + 0.03f, a4, 0.6f, 0.0f, kEaseParamMarker), 1e-4f);
    }
    // O C do loop é ignorado (a altura não decai).
    AUREA_CHECK_NEAR(apply_easing(Interpolation::BounceLoop, 4.0f / 4.5f, a4, 1.0f, 1.0f, kEaseParamMarker), 0.0f, 1e-4f);
    // Decrescente: a altura cai (1 − 0,9·C) a cada salto, a duração não.
    f32 previous = 2.0f;
    for (u32 k = 0; k < 4; ++k) {
        const f32 h = 1.0f - apply_easing(Interpolation::BounceDecay, (static_cast<f32>(k) + 1.0f) / 4.5f, a4, 1.0f, 0.5f, kEaseParamMarker);
        AUREA_CHECK_NEAR(h, std::pow(0.55f, static_cast<f32>(k)), 1e-4f);
        AUREA_CHECK(h < previous);
        previous = h;
    }
    // Decaimento 0 = o loop.
    for (int i = 0; i <= 64; ++i)
        AUREA_CHECK_NEAR(apply_easing(Interpolation::BounceDecay, i / 64.0f, a4, 0.7f, 0.0f, kEaseParamMarker),
                         apply_easing(Interpolation::BounceLoop, i / 64.0f, a4, 0.7f, 0.0f, kEaseParamMarker), 1e-6f);
    // O keyframe avalia pela mesma conta (prévia = export).
    Keyframe k; k.interp = Interpolation::BounceDecay; k.bx1 = a4; k.by1 = 0.8f; k.bx2 = 0.4f; k.by2 = kEaseParamMarker;
    for (int i = 0; i <= 64; ++i)
        AUREA_CHECK_NEAR(keyframe_ease(k, i / 64.0f), apply_easing(Interpolation::BounceDecay, i / 64.0f, a4, 0.8f, 0.4f, kEaseParamMarker), 1e-6f);
    Track t;
    t.set(FrameIndex{0}, 10.0f);
    t.set(FrameIndex{90}, 110.0f);
    t.set_interpolation(FrameIndex{0}, Interpolation::BounceLoop, a4, 1.0f, 0.0f, kEaseParamMarker);
    AUREA_CHECK_EQ(t.keys[0].interp, Interpolation::BounceLoop);
    AUREA_CHECK_NEAR(t.sample(FrameIndex{10}), 110.0f, 1e-3f);   // 1º pouso: meio arco = 90/9 = 10 quadros
    AUREA_CHECK_NEAR(t.sample(FrameIndex{20}), 10.0f, 1e-3f);    // topo do 1º salto: volta ao valor inicial
    AUREA_CHECK_NEAR(t.sample(FrameIndex{30}), 110.0f, 1e-3f);   // 2º pouso
    AUREA_CHECK_NEAR(t.sample(FrameIndex{90}), 110.0f, 1e-6f);
}

// O dono: "a gente move e ele só pula". A curva com parâmetros vira pontos
// livres SEM mudar a forma (a 1ª puxada parte do que está desenhado).
AUREA_TEST(FreeEase, BounceLoopConvertsToEditablePointsWithoutChangingTheShape) {
    for (Interpolation kind : {Interpolation::BounceLoop, Interpolation::BounceDecay, Interpolation::Bounce}) {
        for (u32 n : {1u, 6u, kBounceLoopMaxCount}) {
            const bool classic = kind == Interpolation::Bounce;
            const f32 a = classic ? static_cast<f32>(std::min(n, 8u)) / 8.0f : bounce_loop_pack_count(n);
            const f32 b = classic ? 0.5f : 1.0f;
            std::vector<FreeEasePoint> p;
            free_ease_from_curve(kind, a, b, 0.35f, kEaseParamMarker, 1, p);
            AUREA_CHECK(p.size() >= 2 && p.size() < kFreeEaseMaxPoints);   // sobra espaço para pôr pontos
            if (p.size() < 2) continue;
            AUREA_CHECK_EQ(p.front().x, 0.0f);
            AUREA_CHECK_EQ(p.back().x, 1.0f);
            f32 worst = 0.0f;
            for (int i = 0; i <= 400; ++i) {
                const f32 t = i / 400.0f;
                worst = std::max(worst, std::fabs(free_ease_eval(p, t) - apply_easing(kind, t, a, b, 0.35f, kEaseParamMarker)));
            }
            if (!(worst < 0.03f)) std::printf("kind %d n %u pontos %zu erro %.4f\n", static_cast<int>(kind), n, p.size(), worst);
            AUREA_CHECK_MSG(worst < 0.03f, "a curva livre se afasta do quique");
        }
    }
}

AUREA_TEST(FreeEase, CycleCountGrowsAndShrinksKeepingTheEditedOnes) {
    const auto finite = [](const std::vector<FreeEasePoint>& q) {
        for (usize i = 0; i < q.size(); ++i) {
            if (!std::isfinite(q[i].x + q[i].y + q[i].inX + q[i].inY + q[i].outX + q[i].outY)) return false;
            if (i && q[i].x <= q[i - 1].x) return false;
        }
        return q.size() >= 2 && q.size() <= kFreeEaseMaxPoints && q.back().x == 1.0f && q.back().y == 1.0f;
    };
    std::vector<FreeEasePoint> p;
    free_ease_from_curve(Interpolation::BounceLoop, 2.0f / 15.0f, 1.0f, 0.0f, kEaseParamMarker, 1, p);
    AUREA_CHECK_EQ(free_ease_cycles(p), 3u);
    // Mexe no 1º vale e troca a quantidade: ele continua mexido.
    const u32 valley = free_ease_turns(p)[2];
    p[valley].y -= 0.2f;
    const f32 edited = p[valley].y;
    for (f32 n : {1.0f, 2.0f, 5.0f, 8.0f}) {
        const auto q = free_ease_with_cycles(p, n);
        AUREA_CHECK(finite(q));
        AUREA_CHECK_EQ(free_ease_cycles(q), static_cast<u32>(n));
        AUREA_CHECK_NEAR(q[free_ease_turns(q)[2]].y, edited, 1e-5f);
    }
    // Sem mudar a quantidade, a curva é a mesma.
    const auto same = free_ease_with_cycles(p, 3.0f);
    for (int i = 0; i <= 100; ++i) AUREA_CHECK_NEAR(free_ease_eval(same, i / 100.0f), free_ease_eval(p, i / 100.0f), 1e-4f);
    // Desliza: passos pequenos na alça dão mudanças pequenas na curva.
    f32 worst = 0.0f;
    std::vector<FreeEasePoint> before = free_ease_with_cycles(p, 2.0f);
    for (int s = 1; s <= 200; ++s) {
        const auto q = free_ease_with_cycles(p, 2.0f + s * 0.01f);
        AUREA_CHECK(finite(q));
        f32 sum = 0.0f;
        for (int i = 0; i <= 100; ++i) sum += std::fabs(free_ease_eval(q, i / 100.0f) - free_ease_eval(before, i / 100.0f));
        worst = std::max(worst, sum / 101.0f);
        before = q;
    }
    AUREA_CHECK(worst < 0.05f);
    // Uma curva sem vaivém ganha ciclos; todas as famílias seguem válidas e respeitam o teto.
    free_ease_linear(p);
    AUREA_CHECK_EQ(free_ease_cycles(p), 0u);
    const auto wave = free_ease_with_cycles(p, 2.0f);
    AUREA_CHECK_EQ(free_ease_cycles(wave), 2u);
    AUREA_CHECK_NEAR(free_ease_eval(wave, 0.2f), 1.0f, 1e-3f);
    AUREA_CHECK_NEAR(free_ease_eval(wave, 0.4f), 0.0f, 1e-3f);
    for (Interpolation k : {Interpolation::Elastic, Interpolation::Bounce, Interpolation::Overshoot, Interpolation::Repeat,
                            Interpolation::Steps, Interpolation::PingPong, Interpolation::Wave, Interpolation::Random, Interpolation::Cyclic}) {
        free_ease_from_curve(k, 0.3f, 0.4f, 1.0f, 1.0f, 1, p);
        for (f32 n = 0.0f; n <= 32.0f; n += 0.37f) AUREA_CHECK(finite(free_ease_with_cycles(p, n)));
    }
}

AUREA_TEST(FreeEase, LinearIsIdentityAndEndpointsAreExact) {
    std::vector<FreeEasePoint> p;
    free_ease_linear(p);
    for (int i = 0; i <= 32; ++i) AUREA_CHECK_NEAR(free_ease_eval(p, i / 32.0f), i / 32.0f, 1e-5f);
    AUREA_CHECK_EQ(free_ease_eval(p, 0.0f), 0.0f);
    AUREA_CHECK_EQ(free_ease_eval(p, 1.0f), 1.0f);
    AUREA_CHECK_EQ(free_ease_eval(p, -1.0f), 0.0f);
    AUREA_CHECK_EQ(free_ease_eval(p, 2.0f), 1.0f);
}

AUREA_TEST(FreeEase, InsertKeepsTheShapeAndRemoveRefusesEndpoints) {
    std::vector<FreeEasePoint> p;
    free_ease_from_curve(Interpolation::Bezier, 0.42f, 0.0f, 0.58f, 1.0f, 1, p);
    AUREA_CHECK_EQ(p.size(), static_cast<usize>(2));
    std::vector<f32> before;
    for (int i = 0; i <= 64; ++i) before.push_back(free_ease_eval(p, i / 64.0f));
    // A bézier de um trecho é a mesma conta do keyframe bézier.
    for (int i = 0; i <= 64; ++i) AUREA_CHECK_NEAR(before[static_cast<usize>(i)], cubic_bezier(0.42f, 0.0f, 0.58f, 1.0f, i / 64.0f), 1e-4f);
    AUREA_CHECK(free_ease_insert(p, 0.3f));
    AUREA_CHECK(free_ease_insert(p, 0.7f));
    AUREA_CHECK_EQ(p.size(), static_cast<usize>(4));
    for (int i = 0; i <= 64; ++i) AUREA_CHECK_NEAR(free_ease_eval(p, i / 64.0f), before[static_cast<usize>(i)], 1e-4f);
    AUREA_CHECK(!free_ease_insert(p, 0.0f));
    AUREA_CHECK(!free_ease_insert(p, 0.3f));   // em cima de um ponto
    AUREA_CHECK(!free_ease_remove(p, 0));
    AUREA_CHECK(!free_ease_remove(p, 3));
    AUREA_CHECK(free_ease_remove(p, 1));
    AUREA_CHECK_EQ(p.size(), static_cast<usize>(3));
}

AUREA_TEST(FreeEase, SanitizePinsEndsOrdersPointsAndClampsHandles) {
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    std::vector<FreeEasePoint> p = {
        {0.3f, 0.2f, -0.1f, 0.0f, 0.1f, 0.0f},
        {1.2f, 7.0f, -0.2f, 0.0f, 0.0f, 0.0f},
        {-0.1f, 3.0f, 0.0f, 0.0f, 0.2f, 0.0f},
        {0.6f, nan, 0.0f, 0.0f, 0.0f, 0.0f},
        {0.8f, 9.0f, -0.9f, 0.0f, 0.9f, 0.0f},
    };
    free_ease_sanitize(p);
    AUREA_CHECK_EQ(p.size(), static_cast<usize>(4));
    if (p.size() != 4) return;
    AUREA_CHECK_EQ(p[0].x, 0.0f); AUREA_CHECK_EQ(p[0].y, 0.0f);
    AUREA_CHECK_EQ(p[3].x, 1.0f); AUREA_CHECK_EQ(p[3].y, 1.0f);
    for (usize i = 1; i < p.size(); ++i) AUREA_CHECK(p[i].x > p[i - 1].x);
    // Acima de 1 e abaixo de 0 vale, até a faixa (−4..5).
    AUREA_CHECK_EQ(p[2].y, kFreeEaseYMax);
    // A alça não passa do ponto vizinho (x(s) monotônico em cada trecho).
    AUREA_CHECK(p[2].outX <= 0.2f + 1e-6f);
    AUREA_CHECK(p[2].inX >= -0.5f - 1e-6f);
    AUREA_CHECK_EQ(p[0].inX, 0.0f);
    AUREA_CHECK_EQ(p[3].outX, 0.0f);
}

AUREA_TEST(FreeEase, PresetsBecomeEditablePointsThatFollowTheCurve) {
    struct Case { Interpolation interp; f32 x1, y1, x2, y2; };
    const Case cases[] = {
        {Interpolation::Elastic, 3.0f / 8.0f, 0.25f, 1.0f, kEaseParamMarker},
        {Interpolation::Bounce, 0.375f, 0.5f, 1.0f, kEaseParamMarker},
        {Interpolation::Overshoot, 0.34f, 0.0f, 1.0f, kEaseParamMarker},
        {Interpolation::EaseInOut, 0.0f, 0.0f, 1.0f, 1.0f},
    };
    for (const Case& c : cases) {
        std::vector<FreeEasePoint> p;
        free_ease_from_curve(c.interp, c.x1, c.y1, c.x2, c.y2, 1, p);
        AUREA_CHECK(p.size() >= 2 && p.size() <= kFreeEaseConvertMaxPoints);
        f32 lo = 0.0f, hi = 1.0f, worst = 0.0f;
        for (int i = 0; i <= 512; ++i) {
            const f32 t = i / 512.0f;
            const f32 v = apply_easing(c.interp, t, c.x1, c.y1, c.x2, c.y2);
            lo = std::min(lo, v); hi = std::max(hi, v);
            worst = std::max(worst, std::fabs(free_ease_eval(p, t) - v));
        }
        // O ajuste para em 1 % da altura nas amostras; entre elas, folga.
        AUREA_CHECK(worst <= 0.03f * (hi - lo));
    }
    // O elástico vira picos acima de 1: os pontos guardam o overshoot.
    std::vector<FreeEasePoint> elastic;
    free_ease_from_curve(Interpolation::Elastic, 3.0f / 8.0f, 0.25f, 1.0f, kEaseParamMarker, 1, elastic);
    bool above = false;
    for (const FreeEasePoint& q : elastic) above |= q.y > 1.0f;
    AUREA_CHECK(above);
}

AUREA_TEST(FreeEase, TrackEvaluatesThePointsAndFollowsMoveAndRemove) {
    Track track;
    track.set(FrameIndex{0}, 0.0f);
    track.set(FrameIndex{100}, 10.0f);
    // Um ponto no meio acima do fim (1,6): o valor passa de 10 e volta.
    std::vector<FreeEasePoint> p;
    free_ease_linear(p);
    AUREA_CHECK(free_ease_insert(p, 0.5f));
    if (p.size() != 3) return;
    p[1].y = 1.6f;
    free_ease_sanitize(p);
    track.put_free_ease(FrameIndex{0}, p);
    track.set_interpolation(FrameIndex{0}, Interpolation::FreeCurve, 0.0f, 0.0f, 0.0f, 0.0f);
    AUREA_CHECK_EQ(track.keys[0].interp, Interpolation::FreeCurve);
    AUREA_CHECK_NEAR(track.sample(FrameIndex{50}), 16.0f, 1e-3f);
    AUREA_CHECK_EQ(track.sample(FrameIndex{100}), 10.0f);
    // Mover a marca leva os pontos junto.
    AUREA_CHECK(track.move(FrameIndex{0}, FrameIndex{20}) != kInvalidIndex);
    AUREA_CHECK(track.free_ease(FrameIndex{0}) == nullptr);
    AUREA_CHECK(track.free_ease(FrameIndex{20}) != nullptr);
    AUREA_CHECK_NEAR(track.sample(FrameIndex{60}), 16.0f, 1e-3f);
    // Outra interpolação apaga os pontos.
    track.set_interpolation(FrameIndex{20}, Interpolation::Linear, 0.0f, 0.0f, 1.0f, 1.0f);
    AUREA_CHECK(track.free_ease(FrameIndex{20}) == nullptr);
    AUREA_CHECK_NEAR(track.sample(FrameIndex{60}), 5.0f, 1e-4f);
    // Livre sem pontos: a curva que o trecho TEM vira pontos (a reta continua reta).
    track.set_interpolation(FrameIndex{20}, Interpolation::FreeCurve, 0.0f, 0.0f, 0.0f, 0.0f);
    AUREA_CHECK(track.free_ease(FrameIndex{20}) != nullptr);
    AUREA_CHECK_NEAR(track.sample(FrameIndex{60}), 5.0f, 1e-3f);
    AUREA_CHECK(track.remove(FrameIndex{20}));
    AUREA_CHECK(track.freeEases.empty());
}
