// =============================================================================
//  WebP sem perda (1.2.5, export/WebpEncode.cpp): contêiner RIFF, quadros,
//  tempos e o quadro repetido somado. A conferência dos PIXELS é feita fora,
//  por um decodificador independente (libwebp, pelo Pillow):
//
//    set AUREA_WEBP_DUMP=<pasta>   aurea_tests WebpEncode
//    python tools/check_webp_dump.py <pasta>
//
//  O script compara cada quadro com o .rgba gravado ao lado (byte a byte,
//  pixel transparente conta só pelo alfa).
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/export/ImageEncode.hpp"
#include "aurea/export/WebpEncode.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace aurea;

namespace {

u32 le32(const std::vector<u8>& b, usize at) {
    return u32{b[at]} | (u32{b[at + 1]} << 8) | (u32{b[at + 2]} << 16) | (u32{b[at + 3]} << 24);
}
u32 le24(const std::vector<u8>& b, usize at) { return u32{b[at]} | (u32{b[at + 1]} << 8) | (u32{b[at + 2]} << 16); }
bool fourcc(const std::vector<u8>& b, usize at, const char* c) { return b.size() >= at + 4 && std::memcmp(b.data() + at, c, 4) == 0; }

struct Chunk { std::string id; usize at; u32 size; };

std::vector<Chunk> chunks(const std::vector<u8>& b, usize from, usize to) {
    std::vector<Chunk> out;
    usize at = from;
    while (at + 8 <= to) {
        Chunk c{std::string(reinterpret_cast<const char*>(b.data() + at), 4), at + 8, le32(b, at + 4)};
        out.push_back(c);
        at += 8 + c.size + (c.size & 1);
    }
    return out;
}

/// Imagem de teste: degradê, círculo com borda suave (alfa parcial) e fundo transparente.
std::vector<u8> test_frame(u32 w, u32 h, u32 shift) {
    std::vector<u8> px(static_cast<usize>(w) * h * 4);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            u8* p = &px[(static_cast<usize>(y) * w + x) * 4];
            const f32 dx = static_cast<f32>(x) - static_cast<f32>(w) * 0.5f - static_cast<f32>(shift);
            const f32 dy = static_cast<f32>(y) - static_cast<f32>(h) * 0.5f;
            const f32 d = std::sqrt(dx * dx + dy * dy);
            const f32 edge = std::clamp(static_cast<f32>(h) * 0.35f - d, 0.0f, 3.0f) / 3.0f;   // 3 px de borda suave
            p[0] = static_cast<u8>((x * 255) / std::max<u32>(1, w - 1));
            p[1] = static_cast<u8>((y * 255) / std::max<u32>(1, h - 1));
            p[2] = static_cast<u8>((x * 7 + y * 13 + shift * 31) & 0xff);
            p[3] = static_cast<u8>(std::lround(edge * 255.0f));
        }
    return px;
}

void dump(const char* name, const std::vector<u8>& webp, const std::vector<std::vector<u8>>& frames, u32 w, u32 h) {
    const char* dir = std::getenv("AUREA_WEBP_DUMP");
    if (!dir || !*dir) return;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(fs::u8path(dir), ec);
    const auto put = [&](const std::string& file, const void* data, usize n) {
        if (std::FILE* f = std::fopen((fs::u8path(dir) / file).string().c_str(), "wb")) { std::fwrite(data, 1, n, f); std::fclose(f); }
    };
    put(std::string(name) + ".webp", webp.data(), webp.size());
    for (usize i = 0; i < frames.size(); ++i)
        put(std::string(name) + "." + std::to_string(i) + "." + std::to_string(w) + "x" + std::to_string(h) + ".rgba",
            frames[i].data(), frames[i].size());
}

} // namespace

AUREA_TEST(WebpEncode, SingleFrameIsASimpleLosslessFile) {
    const u32 w = 97, h = 61;   // tamanhos ímpares: blocos do preditor pela metade
    const std::vector<u8> frame = test_frame(w, h, 0);
    std::vector<u8> file;
    AUREA_CHECK(encode_webp(frame.data(), w, h, true, file).ok());
    AUREA_CHECK(fourcc(file, 0, "RIFF") && fourcc(file, 8, "WEBP") && fourcc(file, 12, "VP8L"));
    AUREA_CHECK_EQ(le32(file, 4), static_cast<u32>(file.size() - 8));
    AUREA_CHECK_EQ(file[20], u8{0x2f});
    // Cabeçalho VP8L: 14 bits de largura-1, 14 de altura-1, 1 de alfa, 3 de versão (0).
    const u32 bits = le32(file, 21);
    AUREA_CHECK_EQ((bits & 0x3fff) + 1, w);
    AUREA_CHECK_EQ(((bits >> 14) & 0x3fff) + 1, h);
    AUREA_CHECK_EQ((bits >> 28) & 1u, 1u);
    AUREA_CHECK_EQ(bits >> 29, 0u);
    // Sem perda e comprimido: menor que o RGBA cru.
    AUREA_CHECK(file.size() < frame.size());
    dump("simples", file, {frame}, w, h);

    // Um WebpWriter com um quadro só gera o MESMO arquivo simples.
    WebpWriter one;
    AUREA_CHECK(one.open_memory(w, h, true).ok());
    AUREA_CHECK(one.add_frame(frame.data(), 100).ok());
    AUREA_CHECK(one.finish().ok());
    AUREA_CHECK(one.bytes() == file);
}

AUREA_TEST(WebpEncode, AnimationHasLoopFramesDurationsAndMergesRepeats) {
    const u32 w = 64, h = 48;
    std::vector<std::vector<u8>> frames = {test_frame(w, h, 0), test_frame(w, h, 4), test_frame(w, h, 4), test_frame(w, h, 8)};
    WebpWriter writer;
    AUREA_CHECK(writer.open_memory(w, h, true).ok());
    for (u32 i = 0; i < frames.size(); ++i) AUREA_CHECK(writer.add_frame(frames[i].data(), webp_frame_duration_ms(i, 30.0)).ok());
    AUREA_CHECK(writer.finish().ok());
    const std::vector<u8>& b = writer.bytes();
    AUREA_CHECK(fourcc(b, 0, "RIFF") && fourcc(b, 8, "WEBP"));
    AUREA_CHECK_EQ(le32(b, 4), static_cast<u32>(b.size() - 8));
    const auto top = chunks(b, 12, b.size());
    AUREA_CHECK(top.size() == 5);   // VP8X, ANIM, 3 ANMF (o repetido somou)
    if (top.size() != 5) return;
    AUREA_CHECK(top[0].id == "VP8X" && top[0].size == 10);
    AUREA_CHECK_EQ(b[top[0].at] & 0x12u, 0x12u);          // animação + alfa
    AUREA_CHECK_EQ(le24(b, top[0].at + 4) + 1, w);
    AUREA_CHECK_EQ(le24(b, top[0].at + 7) + 1, h);
    AUREA_CHECK(top[1].id == "ANIM" && top[1].size == 6);
    AUREA_CHECK_EQ(b[top[1].at + 4] | (b[top[1].at + 5] << 8), 0);   // laço infinito
    const u32 expected[3] = {webp_frame_duration_ms(0, 30.0), webp_frame_duration_ms(1, 30.0) + webp_frame_duration_ms(2, 30.0),
                             webp_frame_duration_ms(3, 30.0)};
    for (u32 i = 0; i < 3; ++i) {
        const Chunk& f = top[2 + i];
        AUREA_CHECK(f.id == "ANMF");
        AUREA_CHECK_EQ(le24(b, f.at + 6) + 1, w);
        AUREA_CHECK_EQ(le24(b, f.at + 9) + 1, h);
        AUREA_CHECK_EQ(le24(b, f.at + 12), expected[i]);
        AUREA_CHECK(fourcc(b, f.at + 16, "VP8L"));
    }
    AUREA_CHECK_EQ(writer.frames_written(), 3u);
    // 30 fps: 33 + 34 + 33 ms, sem deriva.
    AUREA_CHECK_EQ(webp_frame_duration_ms(0, 30.0) + webp_frame_duration_ms(1, 30.0) + webp_frame_duration_ms(2, 30.0), 100u);
    dump("animado", b, {frames[0], frames[1], frames[3]}, w, h);
}

AUREA_TEST(WebpEncode, FlatAndOpaqueFramesCompressHard) {
    const u32 w = 320, h = 180;
    std::vector<u8> flat(static_cast<usize>(w) * h * 4);
    for (usize i = 0; i < flat.size(); i += 4) { flat[i] = 20; flat[i + 1] = 120; flat[i + 2] = 220; flat[i + 3] = 255; }
    std::vector<u8> file;
    AUREA_CHECK(encode_webp(flat.data(), w, h, false, file).ok());
    AUREA_CHECK(file.size() < 600);   // uma cor só: as cópias do LZ77 levam quase nada
    dump("chapado", file, {flat}, w, h);
    // Plano e estimativa: o WebP segue as medidas do GIF.
    ImageExportSettings s;
    s.format = ImageExportFormat::Webp;
    const ImageExportPlan p = plan_image_export(s, 1920, 1080, 30.0, 90, true);
    AUREA_CHECK_EQ(p.width, kGifDefaultWidth);
    AUREA_CHECK(std::fabs(p.fps - kGifDefaultFps) < 1e-9);
    AUREA_CHECK(p.alpha);
    AUREA_CHECK(estimate_image_export_bytes(ImageExportFormat::Webp, p.width, p.height, p.frames, true) > 0);
}
