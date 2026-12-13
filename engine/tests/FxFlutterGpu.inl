// FlutterCut: a sequência de quadros medida no After Effects (camada branca de 600
// quadros sobre um sólido preto oculto como camada que entra). F = branco (saída),
// b = preto (entrada), R/G/B = cores puras do padrão.
namespace fx_flutter_test {

struct Param { const char* id; f32 v[3]; };
struct Case { Param params[8]; i64 first; const char* want; };

const Case kCases[] = {
    {{}, 0, "FFbbFFbbFFbbFFbb"},
    {{{"from_start_frames", {6}}, {"from_end_frames", {1}}, {"to_start_frames", {1}}, {"to_end_frames", {6}}}, 49,
     "FFFFFFbFFFFFFbFFFFFbbFFFFFbb"},
    {{{"from_start_frames", {6}}, {"from_end_frames", {1}}, {"to_start_frames", {1}}, {"to_end_frames", {6}}}, 168,
     "FFFFFbbFFFFFbbFFFFbbb"},
    {{{"color1", {1, 0, 0}}, {"color1_frames", {1}}, {"color1_position", {1}}, {"color2", {0, 1, 0}}, {"color2_frames", {1}}, {"color2_position", {0}}}, 0,
     "GFFRbbGFFRbbGFFRbb"},
    {{{"color1", {1, 0, 0}}, {"color1_frames", {1}}, {"color1_position", {2}}, {"color2", {0, 0, 1}}, {"color2_frames", {2}}, {"color2_position", {3}}}, 0,
     "FFBBbbRBBFFBBbbRBBFF"},
    {{{"invert", {1}}}, 0, "bbbbbbbbbbbb"},
    {{{"invert", {4}}, {"invert_length", {2}}, {"normal_before", {1}}, {"normal_after", {1}}}, 0, "FbFbFbFbFbFb"},
};

char classify(const f32* px) {
    const auto on = [](f32 v) { return v > 0.5f; };
    if (on(px[0]) && on(px[1]) && on(px[2])) return 'F';
    if (on(px[0])) return 'R';
    if (on(px[1])) return 'G';
    if (on(px[2])) return 'B';
    return 'b';
}

} // namespace fx_flutter_test

AUREA_TEST(FxFlutterGpu, CutsLikeTheMeasuredSequence) {
    if (!gpu().ok) return;
    using namespace fx_flutter_test;
    Scene scene(16, 16, 30.0);
    scene.comp->set_duration(FrameIndex{600});
    const LayerId white = scene.solid(16, 16, Vec4{1, 1, 1, 1}, 8, 8);
    const LayerId black = scene.solid(16, 16, Vec4{0, 0, 0, 1}, 8, 8);
    scene.comp->layer(white)->end = FrameIndex{600};
    scene.comp->layer(black)->end = FrameIndex{600};
    scene.comp->layer(black)->visible = false;
    scene.comp->reorder_layer(white, scene.comp->order().size() - 1);
    for (const Case& c : kCases) {
        scene.comp->layer(white)->effects.clear();
        EffectInstance& fx = scene.add_effect(white, "aurea.transition.flutter_cut_frames");
        const ParameterRegistry* r = gpu().effects.params(fx.type);
        for (const Param& p : c.params) {
            if (!p.id) break;
            const u32 s = r->find(p.id);
            AUREA_CHECK_MSG(s < r->count(), p.id);
            if (s >= r->count()) continue;
            fx.params[s].constant = std::string_view(p.id).rfind("color", 0) == 0 && std::string_view(p.id).find('_') == std::string_view::npos
                                        ? ParamValue::color(p.v[0], p.v[1], p.v[2], 1.0f) : ParamValue::scalar(p.v[0]);
        }
        const u32 bg = r->find("background");
        fx.params[bg].constant.ref = black.pack();
        fx.params[bg].constant.v[0] = static_cast<f32>(black.index);
        std::string got;
        for (usize k = 0; c.want[k]; ++k) got += classify(scene.render(FrameIndex{c.first + static_cast<i64>(k)}).at(8, 8));
        std::printf("\n      %s\n      %s", c.want, got.c_str());
        AUREA_CHECK_MSG(got == c.want, c.want);
    }
    std::printf("\n      ");
}
