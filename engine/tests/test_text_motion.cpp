// 1.1.5 · Animações prontas do texto (Estúdio): catálogo, avaliação, troca de
// letras na vaga, desfazer, copiar/colar e o arquivo.
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/text/TextMotion.hpp"
#include "aurea/text/TextTransform.hpp"
#include "aurea/timeline/Layer.hpp"

#include <cmath>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

using namespace aurea;
using namespace aurea::text;

namespace {
u32 motion_id(const std::string& key) {
    for (u32 id = 1; id <= motion_count(); ++id) if (key == motion_spec(id)->key) return id;
    return 0;
}

struct Rig {
    Engine e;
    u64 id = 0;
    Rig() {
        EngineConfig config; config.disableAutosave = true; config.workerCount = 1;
        AUREA_CHECK(e.initialize(config).ok());
        AUREA_CHECK(e.new_project(320, 180, 30, nullptr).ok());
        const auto added = e.add_text("ABCD");
        AUREA_CHECK(added.ok());
        if (added.ok()) id = *added;
    }
    ~Rig() { e.shutdown(); }
    bool undo() {
        Command u;
        u.type = CommandType::Undo;
        return e.apply_command(u).ok();
    }
    Layer* layer(u32 at = 0) {
        auto& t = e.project()->timeline();
        Composition* c = t.composition(t.current());
        return at ? c->layer(c->order().at(at)) : c->layer(LayerId::unpack(id));
    }
};

TextData text_with(u32 id, f32 progress, const char* content = "ABCD") {
    TextData t;
    t.content = content;
    t.size = 100;
    t.animators.push_back(make_motion_animator(id));
    t.animators[0].motionProgress = progress;
    return t;
}
std::string content_at(const TextData& t, std::vector<u32>* slots = nullptr) {
    TextData out = t;
    apply_text_content(t, TrackSet{}, 0, 30, out);
    if (slots) *slots = out.charSlots;
    return out.content;
}
} // namespace

AUREA_TEST(TextMotion, EveryAnimationRestsOnTheText) {
    std::set<std::string> keys;
    f32 v[kMotionSampleLetters * kMotionSampleFloats];
    const std::string sample = kMotionSample;
    for (u32 id = 1; id <= motion_count(); ++id) {
        const MotionSpec& s = *motion_spec(id);
        AUREA_CHECK(keys.insert(s.key).second);
        // Entrada: no lugar em 100 %. Saída: no lugar em 0 %.
        AUREA_CHECK(motion_sample(id, s.out ? 0.0f : 1.0f, v, static_cast<u32>(std::size(v))) == kMotionSampleLetters);
        bool rest = true;
        for (u32 i = 0; i < kMotionSampleLetters; ++i) {
            const f32* g = v + i * kMotionSampleFloats;
            rest = rest && std::fabs(g[0]) < 1e-3f && std::fabs(g[1]) < 1e-3f && std::fabs(g[2] - 1) < 1e-3f && std::fabs(g[3] - 1) < 1e-3f
                && std::fabs(g[4]) < 1e-2f && g[5] > 0.999f && g[6] < 1e-3f && g[10] < 1e-3f && static_cast<char>(g[11]) == sample[i];
        }
        if (!rest) std::printf("fora do lugar: %s\n", s.key);
        AUREA_CHECK(rest);
        // E mexe em algum instante, sem número inválido.
        bool moved = false, finite = true;
        for (u32 step = 0; step <= 40; ++step) {
            (void)motion_sample(id, step / 40.0f, v, static_cast<u32>(std::size(v)));
            for (u32 i = 0; i < kMotionSampleLetters; ++i) {
                const f32* g = v + i * kMotionSampleFloats;
                for (u32 k = 0; k < kMotionSampleFloats; ++k) finite = finite && std::isfinite(g[k]);
                moved = moved || std::fabs(g[0]) > 0.02f || std::fabs(g[1]) > 0.02f || std::fabs(g[2] - 1) > 0.02f || g[5] < 0.98f
                    || g[10] > 0.02f || static_cast<char>(g[11]) != sample[i];
            }
        }
        if (!moved) std::printf("parada: %s\n", s.key);
        AUREA_CHECK(moved && finite);
    }
    AUREA_CHECK(motion_spec(0) == nullptr && motion_spec(motion_count() + 1) == nullptr);
}

AUREA_TEST(TextMotion, TypingShowsOneLetterAtATime) {
    const std::vector<GlyphUnits> units{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
    std::vector<GlyphAnim> out;
    const TextData half = text_with(motion_id("type_plain"), 50);
    evaluate_text_animators(half, TrackSet{}, 0, 30, units, 4, 1, 1, out);
    AUREA_CHECK(out[0].opacity == 1 && out[1].opacity == 1 && out[2].opacity == 0 && out[3].opacity == 0);
    AUREA_CHECK(!has_content_animators(half));
    const TextData erase = text_with(motion_id("erase_end"), 50);
    evaluate_text_animators(erase, TrackSet{}, 0, 30, units, 4, 1, 1, out);
    AUREA_CHECK(out[0].opacity == 1 && out[1].opacity == 1 && out[2].opacity == 0 && out[3].opacity == 0);
    // O cursor ocupa a vaga da próxima letra e some no fim; o texto não anda.
    const TextData bar = text_with(motion_id("type_bar"), 50);
    std::vector<u32> slots;
    AUREA_CHECK(content_at(bar, &slots) == "AB|D");
    AUREA_CHECK(slots.size() == 4 && (slots[2] & 0x1FFFFFu) == 'C' && slots[0] == 0);
    evaluate_text_animators(bar, TrackSet{}, 0, 30, units, 4, 1, 1, out);
    AUREA_CHECK(out[2].opacity == 1 && out[3].opacity == 0);
    // Texto 3D não troca letras: sem cursor, a próxima letra continua escondida.
    evaluate_text_animators(bar, TrackSet{}, 0, 30, units, 4, 1, 1, out, false);
    AUREA_CHECK(out[2].opacity == 0);
    AUREA_CHECK(content_at(text_with(motion_id("type_bar"), 100)) == "ABCD");
    AUREA_CHECK(content_at(text_with(motion_id("type_blanks"), 50, "AB D")) == "AB _");
    // Nunca troca a quebra de linha nem perde letras de vários bytes.
    AUREA_CHECK(content_at(text_with(motion_id("type_bar"), 25, "\xC3\xA9\n\xC3\xA7z")) == "\xC3\xA9\n|z");
    const std::string code = content_at(text_with(motion_id("random_code"), 1, "Ab1 x"));
    AUREA_CHECK(code.size() == 5 && code[3] == ' ' && std::isupper(code[0]) && std::islower(code[1]) && std::isdigit(code[2]));
}

AUREA_TEST(TextMotion, GalleryIsOneUndoAndKeysTheWholeClip) {
    Rig r;
    const i32 index = r.e.apply_text_motion(r.id, motion_id("fly_top_in"), -1);
    AUREA_CHECK(index == 0);
    AUREA_CHECK(r.e.apply_text_motion(r.id, motion_id("grow"), index) == 0);
    AUREA_CHECK(r.e.apply_text_motion(r.id, 60000, index) == -1);
    Layer* l = r.layer();
    AUREA_CHECK(l->text.animators.size() == 1 && l->text.animators[0].motion == motion_id("grow"));
    const Track* t = l->tracks.find(TrackProperty::TextAnimParam, 0, kMotionProgress);
    AUREA_CHECK(t && t->keys.size() == 2 && t->keys[0].value == 0 && t->keys[1].value == 100);
    AUREA_CHECK(t && t->keys[1].time.value - t->keys[0].time.value == l->duration().value - 1);
    // Os campos, os valores e o limite pela API de sempre.
    f32 fields[kTextAnimatorFieldCount];
    AUREA_CHECK(r.e.query_text_animator_fields(r.id, 0, fields, kTextAnimatorFieldCount) && fields[13] == static_cast<f32>(motion_id("grow")));
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, kMotionParam0, 5000));
    const u32 key = kMotionParam0;
    f32 value[2];
    AUREA_CHECK(r.e.query_text_anim_values(r.id, 0, &key, 1, value) == 1 && value[0] == 1000);
    AUREA_CHECK(r.e.reset_text_motion(r.id, 0) && r.layer()->text.animators[0].motionParams[0] == 0);
    AUREA_CHECK(r.undo() && r.undo());      // restaurar, valor
    AUREA_CHECK(r.undo());                    // a galeria inteira
    AUREA_CHECK(r.layer()->text.animators.empty());
    AUREA_CHECK(!r.layer()->tracks.find(TrackProperty::TextAnimParam, 0, kMotionProgress));
}

AUREA_TEST(TextMotion, CopyPasteAndProjectKeepTheAnimation) {
    Rig r;
    AUREA_CHECK(!r.e.has_text_motion_clipboard());
    AUREA_CHECK(r.e.apply_text_motion(r.id, motion_id("grow_spin"), -1) == 0);
    AUREA_CHECK(r.e.set_text_anim_param(r.id, 0, kMotionParam0, 90));
    AUREA_CHECK(r.e.set_text_animator_field(r.id, 0, 18, 1));      // por palavra
    AUREA_CHECK(r.e.copy_text_motions(r.id, -1) == 1 && r.e.has_text_motion_clipboard());
    const auto other = r.e.add_text("OUTRO");
    AUREA_CHECK(other.ok());
    if (!other.ok()) return;
    auto& timeline = r.e.project()->timeline();
    Layer* target = timeline.composition(timeline.current())->layer(LayerId::unpack(*other));
    target->end = FrameIndex{target->start.value + 20};
    AUREA_CHECK(r.e.paste_text_motions(*other) == 1);
    const Track* t = target->tracks.find(TrackProperty::TextAnimParam, 0, kMotionProgress);
    AUREA_CHECK(t && t->keys.size() == 2 && t->keys[1].time.value - t->keys[0].time.value == 19);

    const std::string path = (std::filesystem::temp_directory_path() / "aurea_text_motion.aurea").string();
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    u32 found = 0;
    auto& loaded = r.e.project()->timeline();
    const Composition* c = loaded.composition(loaded.current());
    for (u32 i = 0; i < c->order().size(); ++i) {
        const Layer* l = c->layer(c->order().at(i));
        if (!l || l->text.animators.empty()) continue;
        const TextAnimator& a = l->text.animators[0];
        const Track* keys = l->tracks.find(TrackProperty::TextAnimParam, 0, kMotionProgress);
        if (a.motion == motion_id("grow_spin") && a.motionParams[0] == 90 && a.selector.basedOn == 1 && keys && keys->keys.size() == 2) ++found;
    }
    AUREA_CHECK(found == 2);
    std::filesystem::remove(path);
}
