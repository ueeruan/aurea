#include "TestFramework.hpp"
#include "aurea/project/Psd.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/Engine.hpp"
#include <algorithm>
#include <filesystem>
#include "aurea/core/Time.hpp"
using namespace aurea;
namespace aurea::psd { void set_import_failure_after_for_testing(i32 after) noexcept; }
#define PSD_REQUIRE(expr) do { const bool passed = (expr); AUREA_CHECK(passed); if (!passed) return; } while (false)
namespace {
using Bytes=std::vector<u8>;
void w(Bytes& b,u16 v) { b.push_back(static_cast<u8>(v>>8)); b.push_back(static_cast<u8>(v)); }
void d(Bytes& b,u32 v) { w(b,static_cast<u16>(v>>16)); w(b,static_cast<u16>(v)); }
void tag(Bytes& b,const char* s) { b.insert(b.end(),s,s+4); }
void block(Bytes& b,const Bytes& v) { d(b,static_cast<u32>(v.size())); b.insert(b.end(),v.begin(),v.end()); }
Bytes fixture(bool rle=false) {
    Bytes b; tag(b,"8BPS");w(b,1); b.insert(b.end(),6,0);w(b,4);d(b,4);d(b,8);w(b,8);w(b,3);d(b,0);d(b,0);
    Bytes info, pixels;w(info,2);
    for(u32 i=0;i<2;++i) {
        d(info,1);d(info,i*3);d(info,3);d(info,i*3+2);w(info,4);
        for(i16 c: {i16(0),i16(1),i16(2),i16(-1)}) {
            w(info,static_cast<u16>(c));d(info,rle?12:6);
            w(pixels,rle?1:0); if(rle){w(pixels,3);w(pixels,3);}
            const u8 value=c==-1?u8(128):c==static_cast<i16>(i)?u8(255):u8(0);
            for(u32 y=0;y<2;++y){if(rle)pixels.push_back(1);pixels.push_back(value);pixels.push_back(value);}
        }
        tag(info,"8BIM");tag(info,i?"mul ":"norm");info.push_back(i?128:255);info.push_back(0);info.push_back(i?2:0);info.push_back(0);
        Bytes extra;d(extra,0);d(extra,0);extra.push_back(1);extra.push_back(static_cast<u8>('A'+i));w(extra,0);block(info,extra);
    }
    info.insert(info.end(),pixels.begin(),pixels.end());Bytes lm;block(lm,info);d(lm,0);block(b,lm);return b;
}
}
AUREA_TEST(Psd, RawAndPackbitsPreserveLayers) {
    for(bool rle:{false,true}) {psd::Document doc;PSD_REQUIRE(psd::read(fixture(rle),doc).ok());
        AUREA_CHECK_EQ(doc.width,8u);AUREA_CHECK_EQ(doc.layers.size(),2u);
        // Photoshop grava de baixo para cima: o registro 1 é a camada da frente.
        AUREA_CHECK_EQ(doc.layers[1].rgba[0],255);AUREA_CHECK_EQ(doc.layers[1].rgba[3],128);
        AUREA_CHECK_EQ(doc.layers[0].left,3);AUREA_CHECK(!doc.layers[0].visible);
        AUREA_CHECK_EQ(doc.layers[0].blend,BlendMode::Multiply);
    }
}
AUREA_TEST(Psd, PaddedAnd8B64TaggedBlocksAndUnknownTrailersStillImport) {
    // 0.2.7: o Photoshop alinha os blocos depois da máscara global em 4 bytes e
    // usa "8B64"; outros programas deixam assinaturas próprias no fim.
    auto b = fixture();
    const u32 lmAt = 26 + 4 + 4;   // sem modo de cor nem recursos de imagem
    Bytes extra; extra.insert(extra.end(), {0, 0});
    tag(extra, "8B64"); tag(extra, "FMsk"); d(extra, 2); extra.insert(extra.end(), {9, 9});
    extra.insert(extra.end(), {0, 0}); tag(extra, "XXXX"); tag(extra, "junk"); d(extra, 0);
    const u32 oldLen = (u32(b[lmAt]) << 24) | (u32(b[lmAt + 1]) << 16) | (u32(b[lmAt + 2]) << 8) | b[lmAt + 3];
    const u32 newLen = oldLen + static_cast<u32>(extra.size());
    b[lmAt] = u8(newLen >> 24); b[lmAt + 1] = u8(newLen >> 16); b[lmAt + 2] = u8(newLen >> 8); b[lmAt + 3] = u8(newLen);
    b.insert(b.begin() + lmAt + 4 + oldLen, extra.begin(), extra.end());
    psd::Document doc; PSD_REQUIRE(psd::read(b, doc).ok());
    AUREA_CHECK_EQ(doc.layers.size(), 2u);
}
AUREA_TEST(Psd, FlattenedFileImportsTheCompositeAsOneLayer) {
    // Sem registros de camada: a imagem composta vira uma camada (0.2.7).
    Bytes b; tag(b,"8BPS");w(b,1); b.insert(b.end(),6,0);w(b,3);d(b,2);d(b,4);w(b,8);w(b,3);d(b,0);d(b,0);d(b,0);
    w(b,0);   // composta sem compressão, planar: R, G, B
    for (u8 c : {u8(200), u8(100), u8(50)}) b.insert(b.end(), 8, c);
    psd::Document doc; PSD_REQUIRE(psd::read(b, doc).ok());
    PSD_REQUIRE(doc.layers.size() == 1);
    AUREA_CHECK_EQ(doc.layers[0].width, 4u); AUREA_CHECK_EQ(doc.layers[0].height, 2u);
    AUREA_CHECK_EQ(doc.layers[0].rgba[0], 200); AUREA_CHECK_EQ(doc.layers[0].rgba[1], 100);
    AUREA_CHECK_EQ(doc.layers[0].rgba[2], 50); AUREA_CHECK_EQ(doc.layers[0].rgba[3], 255);
}
AUREA_TEST(Psd, DecodedBudgetIncludesLayersAndChannelScratch) {
    for (bool rle : {false, true}) {
        const auto bytes = fixture(rle);
        psd::Document doc; doc.width = 777;
        AUREA_CHECK_EQ(psd::read(bytes, doc, 39).code(), Errc::BudgetExceeded);
        AUREA_CHECK_EQ(doc.width, 777u);
        AUREA_CHECK(doc.layers.empty());
        PSD_REQUIRE(psd::read(bytes, doc, 40).ok());
        AUREA_CHECK_EQ(doc.layers.size(), usize{2});
    }
}
AUREA_TEST(Psd, RelativeMaskCoordinatesDoNotOverflow) {
    for (i32 position : {i32(2147483640), i32(-2147483640)}) {
        Bytes b; tag(b,"8BPS");w(b,1);b.insert(b.end(),6,0);w(b,4);d(b,1);d(b,1);w(b,8);w(b,3);d(b,0);d(b,0);
        Bytes info;w(info,1);d(info,static_cast<u32>(position));d(info,static_cast<u32>(position));
        d(info,static_cast<u32>(position+1));d(info,static_cast<u32>(position+1));w(info,1);w(info,static_cast<u16>(-2));d(info,3);
        tag(info,"8BIM");tag(info,"norm");info.insert(info.end(),{255,0,0,0});
        const i32 relative=position>0?16:-16;
        Bytes mask;d(mask,static_cast<u32>(relative));d(mask,static_cast<u32>(relative));
        d(mask,static_cast<u32>(relative+1));d(mask,static_cast<u32>(relative+1));mask.insert(mask.end(),{0,1});w(mask,0);
        Bytes extra;block(extra,mask);d(extra,0);extra.insert(extra.end(),{1,'A',0,0});block(info,extra);
        w(info,0);info.push_back(255);Bytes lm;block(lm,info);d(lm,0);block(b,lm);
        psd::Document doc;PSD_REQUIRE(psd::read(b,doc).ok());PSD_REQUIRE(doc.layers.size()==1);
        AUREA_CHECK_EQ(doc.layers[0].rgba[3],0);
    }
}
AUREA_TEST(Psd, TruncationNeverReturnsPartialDocument) {
    auto b=fixture(true);
    for(usize n=0;n<b.size();++n) {psd::Document doc;doc.width=777;AUREA_CHECK(!psd::read(std::span(b).first(n),doc).ok());AUREA_CHECK_EQ(doc.width,777u);}
    b[18]=255; b[19]=255;psd::Document doc;AUREA_CHECK(!psd::read(b,doc).ok());
}

AUREA_TEST(Psd, PhotopeaMinifiedZipAcceptsOnlyAlignedZeroPadding) {
    const auto psd_with_channel = [](const Bytes& compressed) {
        Bytes b;
        tag(b, "8BPS"); w(b, 1); b.insert(b.end(), 6, 0); w(b, 3);
        d(b, 1); d(b, 3); w(b, 8); w(b, 3); d(b, 0); d(b, 0);
        Bytes info;
        w(info, 1); d(info, 0); d(info, 0); d(info, 1); d(info, 3); w(info, 1);
        w(info, 0); d(info, static_cast<u32>(compressed.size()) + 2);
        tag(info, "8BIM"); tag(info, "norm"); info.insert(info.end(), {255, 0, 0, 0});
        Bytes extra;
        d(extra, 0); d(extra, 0); extra.insert(extra.end(), {1, 'A', 0, 0}); block(info, extra);
        w(info, 3);
        info.insert(info.end(), compressed.begin(), compressed.end());
        Bytes layerMask;
        block(layerMask, info); d(layerMask, 0); block(b, layerMask);
        return b;
    };
    const Bytes aligned{0x78, 0x9c, 0x53, 0xe4, 0xe6, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    psd::Document doc;
    PSD_REQUIRE(psd::read(psd_with_channel(aligned), doc).ok());
    PSD_REQUIRE(doc.layers.size() == 1);
    AUREA_CHECK((doc.layers[0].rgba == Bytes{33, 0, 0, 255, 44, 0, 0, 255, 55, 0, 0, 255}));
    Bytes truncated = aligned;
    truncated.erase(truncated.begin() + 7); // removes the final DEFLATE byte, leaving all pixel data
    const Bytes nonZero{0x78, 0x9c, 0x53, 0xe4, 0xe6, 0x66, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
    const Bytes shortData{0x78, 0x9c, 0x53, 0xe4, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00};
    for (const Bytes& rejected : {nonZero, shortData, truncated}) {
        psd::Document result;
        result.width = 777;
        AUREA_CHECK_EQ(psd::read(psd_with_channel(rejected), result).code(), Errc::CorruptData);
        AUREA_CHECK_EQ(result.width, 777u);
        AUREA_CHECK(result.layers.empty());
    }
}

AUREA_TEST(Psd, ImportedLayersAnimateAndSurviveSave) {
    const auto data=fixture(); const std::string path="aurea_test_layers.psd",project="aurea_test_layers.aurea";
    PSD_REQUIRE(fileio::write_atomic(path,data.data(),data.size()).ok());
    Engine e;EngineConfig c;c.disableAutosave=true;c.workerCount=2;PSD_REQUIRE(e.initialize(c).ok());PSD_REQUIRE(e.new_project(8,4,30,nullptr).ok());
    const auto id=e.import_psd(path,"Camadas");PSD_REQUIRE(id.ok());
    auto* root=e.project()->timeline().composition(e.project()->timeline().root());
    auto* nested=e.project()->timeline().composition(root->layer(LayerId::unpack(*id))->nested.composition);
    PSD_REQUIRE(nested);AUREA_CHECK_EQ(nested->order().size(),2u);
    auto* layer=nested->layer(nested->order().at(1));
    auto& track=layer->tracks.get_or_create(TrackProperty::PositionX);track.set(FrameIndex{0},1);track.set(FrameIndex{30},7);
    AUREA_CHECK_EQ(track.value_or(FrameIndex{15},0),4.f);PSD_REQUIRE(e.save_project(project.c_str()).ok());
    PSD_REQUIRE(e.load_project(project.c_str()).ok());
    root=e.project()->timeline().composition(e.project()->timeline().root());
    nested=e.project()->timeline().composition(root->layer(root->order().at(0))->nested.composition);
    PSD_REQUIRE(nested);layer=nested->layer(nested->order().at(1));
    PSD_REQUIRE(layer->tracks.find(TrackProperty::PositionX));
    AUREA_CHECK_EQ(layer->tracks.find(TrackProperty::PositionX)->value_or(FrameIndex{15},0),4.f);
    e.shutdown();fileio::remove_file(path);fileio::remove_file(project);
}

AUREA_TEST(Psd, ExistingImagesLeaveNoUnbudgetedRoomForAnotherImport) {
    const auto bytes = fixture();
    const std::string path = "aurea_test_psd_budget.psd";
    PSD_REQUIRE(fileio::write_atomic(path, bytes.data(), bytes.size()).ok());
    Engine e; EngineConfig cfg; cfg.disableAutosave = true; cfg.workerCount = 1;
    cfg.memoryBudgetBytes = 24u << 10;
    PSD_REQUIRE(e.initialize(cfg).ok());
    PSD_REQUIRE(e.new_project(64, 64, 30, nullptr).ok());
    const std::vector<u8> pixels(31 * 64 * 4, 255);
    PSD_REQUIRE(e.import_image(pixels.data(), 31, 64, "already resident").ok());
    bridge::EngineStatusPOD before{}, after{};
    e.fill_status(before);
    AUREA_CHECK_EQ(e.import_psd(path, "over quota").code(), Errc::BudgetExceeded);
    e.fill_status(after);
    AUREA_CHECK_EQ(after.layerCount, before.layerCount);
    AUREA_CHECK_EQ(after.undoDepth, before.undoDepth);
    AUREA_CHECK_EQ(e.project()->timeline().composition_count(), 1u);
    e.shutdown();
    fileio::remove_file(path);
}

AUREA_TEST(Psd, GroupsMaskUnicodeZipAnd16BitTaggedLayers) {
    for(u32 depth:{8u,16u})for(u32 compression=0;compression<4;++compression) {
        std::vector<u8> bytes;
        const auto path=std::string(AUREA_TEST_DATA_DIR)+"/../fixtures/psd/groups-mask-"+std::to_string(depth)+"-"+std::to_string(compression)+".psd";
        PSD_REQUIRE(fileio::read_all(path,bytes,psd::kMaxFileBytes));psd::Document doc;PSD_REQUIRE(psd::read(bytes,doc).ok());
        PSD_REQUIRE(doc.layers.size()==2);AUREA_CHECK(doc.layers[0].group);AUREA_CHECK_NEAR(doc.layers[0].opacity,128.f/255,.001f);
        const auto& child=doc.layers[1];AUREA_CHECK_EQ(child.parent,0);AUREA_CHECK_EQ(child.name,std::string("Coração"));
        AUREA_CHECK_EQ(child.rgba[0],255);AUREA_CHECK_EQ(child.rgba[3],128);AUREA_CHECK_EQ(child.rgba[7],0);AUREA_CHECK_EQ(child.rgba[15],128);
    }
}
AUREA_TEST(Psd, CompositionAndNestingLimitsRefuseWithoutMutation) {
    Engine e;EngineConfig cfg;cfg.disableAutosave=true;cfg.workerCount=2;
    PSD_REQUIRE(e.initialize(cfg).ok());PSD_REQUIRE(e.new_project(8,4,30,nullptr).ok());
    auto& timeline=e.project()->timeline();auto* root=timeline.composition(timeline.root());
    const auto path=std::string(AUREA_TEST_DATA_DIR)+"/../fixtures/psd/groups-mask-8-2.psd";
    root->set_nesting_depth(kMaxNestingDepth-1);
    AUREA_CHECK(!e.import_psd(path,"too deep").ok());AUREA_CHECK(root->order().empty());
    root->set_nesting_depth(0);
    while(timeline.composition_count()<255)(void)timeline.create_composition("full",8,4,30);
    AUREA_CHECK(!e.import_psd(path,"too many groups").ok());
    AUREA_CHECK_EQ(timeline.composition_count(),255u);AUREA_CHECK(timeline.composition(timeline.root())->order().empty());e.shutdown();
}

AUREA_TEST(Psd, FailedStagingRollsBackFilesAssetsCompositionsAndPreservesRedo) {
    namespace fs = std::filesystem;
    const auto directory = fs::temp_directory_path() / ("aurea-psd-rollback-" + std::to_string(monotonic_ns()));
    std::error_code error; fs::create_directories(directory, error); PSD_REQUIRE(!error);
    const auto input = directory / "layers.psd";
    const auto bytes = fixture(); PSD_REQUIRE(fileio::write_atomic(input.string(), bytes.data(), bytes.size()).ok());
    Engine e; EngineConfig cfg; cfg.disableAutosave = true; cfg.workerCount = 1; cfg.documentsDirectory = directory.string();
    PSD_REQUIRE(e.initialize(cfg).ok()); PSD_REQUIRE(e.new_project(8, 4, 30., "original").ok());
    PSD_REQUIRE(e.add_text("keep").ok()); PSD_REQUIRE(e.add_text("redo").ok());
    PSD_REQUIRE(e.history().undo(e.project()->timeline()));
    e.project()->mark_clean();
    const auto historyDepth = e.history().depth();
    const auto historyBytes = e.history().bytes();
    const auto generation = e.project()->edit_generation();
    for (i32 fail = 0; fail < 8; ++fail) {
        psd::set_import_failure_after_for_testing(fail);
        const auto imported = e.import_psd(input.string(), "failed");
        psd::set_import_failure_after_for_testing(-1);
        AUREA_CHECK(imported.code() == Errc::OutOfMemory);
        AUREA_CHECK_EQ(e.project()->asset_count(), 0u);
        AUREA_CHECK_EQ(e.project()->timeline().composition_count(), 1u);
        const auto* parent = e.project()->timeline().composition(e.project()->timeline().root());
        AUREA_CHECK_EQ(parent->order().size(), 1u);
        AUREA_CHECK_EQ(parent->layer(parent->order().at(0))->text.content, std::string("keep"));
        AUREA_CHECK_EQ(e.history().depth(), historyDepth);
        AUREA_CHECK_EQ(e.history().bytes(), historyBytes);
        AUREA_CHECK(e.history().can_redo());
        AUREA_CHECK(!e.project()->dirty());
        AUREA_CHECK_EQ(e.project()->edit_generation(), generation);
        const auto media = directory / "Media";
        AUREA_CHECK(!fs::exists(media) || fs::directory_iterator(media) == fs::directory_iterator{});
    }
    PSD_REQUIRE(e.import_psd(input.string(), "committed").ok());
    AUREA_CHECK(!e.history().can_redo());
    AUREA_CHECK_EQ(e.project()->asset_count(), 2u);
    e.shutdown(); fs::remove_all(directory, error);
}

AUREA_TEST(Psd, ImportReacquiresParentAfterCompositionTableGrowth) {
    const auto bytes = fixture(); const std::string path = "aurea_test_psd_composition_growth.psd";
    PSD_REQUIRE(fileio::write_atomic(path, bytes.data(), bytes.size()).ok());
    Engine e; EngineConfig cfg; cfg.disableAutosave = true; cfg.workerCount = 1;
    PSD_REQUIRE(e.initialize(cfg).ok()); PSD_REQUIRE(e.new_project(8, 4, 30., "parent").ok());
    auto& timeline = e.project()->timeline();
    while (timeline.composition_count() < 64) (void)timeline.create_composition("existing", 8, 4, 30.);
    const auto imported = e.import_psd(path, "PSD"); PSD_REQUIRE(imported.ok());
    const auto* parent = timeline.composition(timeline.root());
    AUREA_CHECK_EQ(parent->width(), 8u); AUREA_CHECK_EQ(parent->order().size(), 1u);
    const auto* nested = timeline.composition(parent->layer(LayerId::unpack(*imported))->nested.composition);
    PSD_REQUIRE(nested); AUREA_CHECK_EQ(nested->order().size(), 2u);
    AUREA_CHECK_EQ(timeline.composition_count(), 65u);
    PSD_REQUIRE(e.history().undo(timeline));
    AUREA_CHECK(timeline.composition(timeline.root())->order().empty());
    e.shutdown(); fileio::remove_file(path);
}

AUREA_TEST(Gif, AnimatedGifBecomesFramesInAPrecompThatLoops) {
    // 0.2.7 ("o GIF fica parado como imagem"): 2 quadros de 1x1 (vermelho,
    // azul), 100 ms cada. A 30 qps: 3 quadros por imagem, volta de 6.
    const Bytes gif = {
        'G','I','F','8','9','a', 1,0, 1,0, 0x80, 0, 0,
        255,0,0, 0,0,255,
        0x21,0xF9,4, 0,10,0, 0, 0,
        0x2C, 0,0,0,0, 1,0,1,0, 0, 2, 2, 0x44,0x01, 0,
        0x21,0xF9,4, 0,10,0, 0, 0,
        0x2C, 0,0,0,0, 1,0,1,0, 0, 2, 2, 0x4C,0x01, 0,
        0x3B};
    const std::string path = "aurea_test_anim.gif";
    PSD_REQUIRE(fileio::write_atomic(path, gif.data(), gif.size()).ok());
    Engine e; EngineConfig cfg; cfg.disableAutosave = true; cfg.workerCount = 1;
    PSD_REQUIRE(e.initialize(cfg).ok()); PSD_REQUIRE(e.new_project(8, 4, 30., "gif").ok());
    auto& timeline = e.project()->timeline();
    const auto imported = e.import_gif(path, "Anim"); PSD_REQUIRE(imported.ok());
    const auto* parent = timeline.composition(timeline.root());
    const auto* outer = parent->layer(LayerId::unpack(*imported)); PSD_REQUIRE(outer);
    const auto* frames = timeline.composition(outer->nested.composition); PSD_REQUIRE(frames);
    AUREA_CHECK_EQ(frames->order().size(), 2u);
    AUREA_CHECK_EQ(frames->duration().value, i64{6});
    i64 starts[2]{}, ends[2]{}; usize n = 0;
    frames->layers().for_each([&](LayerId, const Layer& l) { if (n < 2) { starts[n] = l.start.value; ends[n] = l.end.value; ++n; } });
    AUREA_CHECK_EQ(std::min(starts[0], starts[1]), i64{0});
    AUREA_CHECK_EQ(std::max(ends[0], ends[1]), i64{6});
    // Toca em loop até o fim da composição: quadro da fonte volta a 0 a cada 6.
    if (parent->duration().value > 6) {
        AUREA_CHECK(outer->timeRemapEnabled);
        AUREA_CHECK_NEAR(static_cast<f32>(outer->source_frame(FrameIndex{outer->start.value + 4})), 4.f, 1e-4f);
        AUREA_CHECK_NEAR(static_cast<f32>(outer->source_frame(FrameIndex{outer->start.value + 7})), 1.f, 1e-4f);
    }
    PSD_REQUIRE(e.history().undo(timeline));
    AUREA_CHECK(timeline.composition(timeline.root())->order().empty());
    e.shutdown(); fileio::remove_file(path);
}

AUREA_TEST(Gif, AnimatedWebpFramesFromThePlatformBecomeTheSameLoopingPrecomp) {
    // 1.2.5: o WebP animado chega já decodificado pela plataforma (Android
    // AImageDecoder, iOS ImageIO): 3 quadros 2x1, 100/100/200 ms; o 2º repete o
    // 1º e vira um trecho só. A 30 qps: 0..6 o primeiro, 6..12 o último.
    const std::string path = "aurea_test_anim.webp";
    const Bytes fake = {'R','I','F','F',0,0,0,0,'W','E','B','P'};   // a chave da pasta é o conteúdo
    PSD_REQUIRE(fileio::write_atomic(path, fake.data(), fake.size()).ok());
    const u8 px[3 * 8] = {255,0,0,255, 0,255,0,128,   255,0,0,255, 0,255,0,128,   0,0,255,255, 0,0,0,0};
    const i32 ms[3] = {100, 100, 200};
    Engine e; EngineConfig cfg; cfg.disableAutosave = true; cfg.workerCount = 1;
    PSD_REQUIRE(e.initialize(cfg).ok()); PSD_REQUIRE(e.new_project(8, 4, 30., "webp").ok());
    auto& timeline = e.project()->timeline();
    const auto imported = e.import_animated_frames(path, "Anim", 2, 1, 3, px, ms); PSD_REQUIRE(imported.ok());
    const auto* parent = timeline.composition(timeline.root());
    const auto* outer = parent->layer(LayerId::unpack(*imported)); PSD_REQUIRE(outer);
    const auto* frames = timeline.composition(outer->nested.composition); PSD_REQUIRE(frames);
    AUREA_CHECK_EQ(frames->order().size(), 2u);
    AUREA_CHECK_EQ(frames->duration().value, i64{12});
    AUREA_CHECK(!e.import_animated_frames(path, "x", 0, 1, 3, px, ms).ok());
    PSD_REQUIRE(e.history().undo(timeline));
    AUREA_CHECK(timeline.composition(timeline.root())->order().empty());
    e.shutdown(); fileio::remove_file(path);
}

namespace {
/// GIF de w×1 (w = 1 ou 2) com paleta vermelho/azul; cada quadro pinta UM pixel.
struct GifFrame { u8 x; u8 color; u8 disposal; };
Bytes tiny_gif(u16 width, const std::vector<GifFrame>& frames, bool fullFirst = false) {
    Bytes g = {'G','I','F','8','9','a', u8(width), u8(width >> 8), 1, 0, 0x80, 0, 0, 255,0,0, 0,0,255};
    for (usize i = 0; i < frames.size(); ++i) {
        const auto& f = frames[i];
        g.insert(g.end(), {0x21,0xF9,4, u8(f.disposal << 2), 10,0, 0, 0});
        if (i == 0 && fullFirst) g.insert(g.end(), {0x2C, 0,0,0,0, 2,0,1,0, 0, 2, 2, 0x04,0x0A, 0});   // 2 px vermelhos
        else g.insert(g.end(), {0x2C, f.x,0,0,0, 1,0,1,0, 0, 2, 2, u8(f.color ? 0x4C : 0x44),0x01, 0});
    }
    g.push_back(0x3B);
    return g;
}
std::vector<Bytes> decode_gif(const Bytes& gif, Status* status = nullptr) {
    std::vector<Bytes> out;
    const Status s = gif::decode_frames(gif.data(), gif.size(), [](void* c, const u8* p, u32 w, u32 h, int) {
        static_cast<std::vector<Bytes>*>(c)->emplace_back(p, p + usize(w) * h * 4); return true;
    }, &out);
    if (status) *status = s;
    return out;
}
}

AUREA_TEST(Gif, RestoreToPreviousDisposalReadsTheCanvasAndNotBeforeTheBuffer) {
    // 2248 (SIGSEGV em stbi__load_gif_main): descarte 3 a partir do 3º quadro.
    // Fundo vermelho; cada quadro seguinte pinta um pixel de azul e é descartado
    // voltando ao de antes: só o pixel do quadro atual fica azul.
    const Bytes gif = tiny_gif(2, {{0,0,1}, {0,1,3}, {1,1,3}, {0,1,3}, {1,1,3}}, true);
    Status status; const auto frames = decode_gif(gif, &status);
    PSD_REQUIRE(status.ok()); PSD_REQUIRE(frames.size() == 5);
    const Bytes red{255,0,0,255}, blue{0,0,255,255};
    const auto pixel = [&](usize f, usize x) { return Bytes(frames[f].begin() + x * 4, frames[f].begin() + x * 4 + 4); };
    AUREA_CHECK(pixel(0, 0) == red && pixel(0, 1) == red);
    for (usize f = 1; f < 5; ++f) {
        const usize lit = f % 2 ? 0 : 1;
        AUREA_CHECK(pixel(f, lit) == blue);
        AUREA_CHECK(pixel(f, 1 - lit) == red);
    }
}

AUREA_TEST(Gif, DamagedHugeAndEndlessFilesAreRefusedOrKeepWhatWasRead) {
    const std::string path = "aurea_test_bad.gif";
    Engine e; EngineConfig cfg; cfg.disableAutosave = true; cfg.workerCount = 1;
    PSD_REQUIRE(e.initialize(cfg).ok()); PSD_REQUIRE(e.new_project(8, 4, 30., "gif").ok());
    auto& timeline = e.project()->timeline();
    const auto import = [&](const Bytes& bytes) {
        AUREA_CHECK(fileio::write_atomic(path, bytes.data(), bytes.size()).ok());
        return e.import_gif(path, "x");
    };
    // Cortado em TODOS os pontos: nunca cai; com um quadro inteiro, vale o que foi lido.
    const Bytes whole = tiny_gif(1, {{0,0,3}, {0,1,3}, {0,0,3}, {0,1,3}});
    for (usize n = 0; n < whole.size(); ++n) {
        Status status; const Bytes cut(whole.begin(), whole.begin() + n);
        const auto frames = decode_gif(cut, &status);
        AUREA_CHECK_EQ(status.ok(), !frames.empty());
        AUREA_CHECK(frames.size() <= 4);
    }
    AUREA_CHECK_EQ(import(Bytes(whole.begin(), whole.begin() + 15)).status().code(), Errc::UnsupportedFormat);
    AUREA_CHECK(import(Bytes(whole.begin(), whole.end() - 20)).ok());
    // Tela gigante no cabeçalho: recusa antes de alocar por ela.
    for (const u16 side : {u16(9000), u16(65535)}) {
        Bytes huge = whole; huge[6] = huge[8] = u8(side); huge[7] = huge[9] = u8(side >> 8);
        AUREA_CHECK_EQ(import(huge).status().code(), Errc::BudgetExceeded);
    }
    Bytes empty = whole; empty[6] = empty[7] = 0;
    AUREA_CHECK_EQ(import(empty).status().code(), Errc::UnsupportedFormat);
    // Mais de 600 quadros.
    std::vector<GifFrame> many;
    for (u32 i = 0; i < 601; ++i) many.push_back({0, u8(i & 1), 1});
    AUREA_CHECK_EQ(import(tiny_gif(1, many)).status().code(), Errc::BudgetExceeded);
    AUREA_CHECK_EQ(timeline.composition(timeline.root())->order().size(), 1u);   // só o cortado entrou
    e.shutdown(); fileio::remove_file(path);
}

AUREA_TEST(Gif, FramesAreKeptOncePerDifferentImageAndInsideTheBudget) {
    psd::FrameStack stack;
    const u8 a[4] = {1, 2, 3, 4}, b[4] = {5, 6, 7, 8};
    AUREA_CHECK(stack.add(a, 1, 1, 40, 8).ok());
    AUREA_CHECK(stack.add(a, 1, 1, 50, 8).ok());
    AUREA_CHECK(stack.add(b, 1, 1, 60, 8).ok());
    AUREA_CHECK_EQ(stack.images.size(), usize{2});
    AUREA_CHECK_EQ(stack.imageOf[1], 0u);
    AUREA_CHECK_EQ(stack.imageOf[2], 1u);
    AUREA_CHECK_EQ(stack.add(a, 1, 1, 70, 8).code(), Errc::BudgetExceeded);
    AUREA_CHECK_EQ(stack.imageOf.size(), usize{3});
}
