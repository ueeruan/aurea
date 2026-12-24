// =============================================================================
//  Aurea / effects / Puppet.cpp
//
//  Malha e ARAP do Fantoche (effects/Puppet.hpp). Igarashi 2005, os dois
//  passos lineares:
//    1. similaridade: cada vértice de um triângulo é escrito nas coordenadas
//       locais (x, y) da aresta oposta no repouso; o erro de cada triângulo
//       só cresce se ele deixar de ser uma cópia girada/escalada de si.
//    2. ajuste de escala: cada triângulo do passo 1 vira uma cópia RÍGIDA
//       (escala 1) do repouso, e as arestas da malha seguem essas cópias.
//  Os pinos entram como restrições de peso alto (o ponto do pino é a soma
//  baricêntrica dos 3 vértices do triângulo dele no repouso). Mínimos
//  quadrados resolvidos por gradiente conjugado (Jacobi) nas equações
//  normais — esparso, sem montar AᵀA.
// =============================================================================
#include "aurea/effects/Puppet.hpp"

#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <numeric>

namespace aurea::puppet {
namespace {

struct Entry { u32 col; f64 val; };
struct Row { Entry e[6]; u32 n = 0; f64 rhs = 0.0; };

/// As linhas em fila, sem as casas vazias de Row: a conta por volta é só isto.
struct Packed {
    struct Run { u32 rows, n; };   ///< `rows` linhas seguidas com `n` entradas cada
    std::vector<Run> runs;
    std::vector<u32> col;
    std::vector<f64> val;
};

template <u32 N>
void normal_run(const u32*& col, const f64*& val, u32 rows, const f64* v, f64* out) noexcept {
    for (u32 i = 0; i < rows; ++i, col += N, val += N) {
        f64 s = 0.0;
        for (u32 k = 0; k < N; ++k) s += val[k] * v[col[k]];
        for (u32 k = 0; k < N; ++k) out[col[k]] += val[k] * s;
    }
}

/// min ‖A x − b‖² (x tem `cols` incógnitas, começa em `x`).
void solve_lsq(const std::vector<Row>& rows, u32 cols, std::vector<f64>& x) {
    std::vector<f64> diag(cols, 0.0);
    for (const Row& r : rows) for (u32 k = 0; k < r.n; ++k) diag[r.e[k].col] += r.e[k].val * r.e[k].val;
    for (f64& d : diag) d = d > 1e-12 ? 1.0 / d : 1.0;
    Packed a;
    a.col.reserve(rows.size() * 5);
    a.val.reserve(rows.size() * 5);
    for (const Row& r : rows) {
        if (a.runs.empty() || a.runs.back().n != r.n) a.runs.push_back({0u, r.n});
        ++a.runs.back().rows;
        for (u32 k = 0; k < r.n; ++k) { a.col.push_back(r.e[k].col); a.val.push_back(r.e[k].val); }
    }
    // out = Aᵀ A v numa passada, somando na mesma ordem das linhas (o resultado é o
    // mesmo bit a bit de calcular A v inteiro antes). As linhas têm 5, 3 ou 2 entradas.
    auto normal = [&](const std::vector<f64>& v, std::vector<f64>& out) {
        std::fill(out.begin(), out.end(), 0.0);
        const u32* col = a.col.data();
        const f64* val = a.val.data();
        for (const Packed::Run& run : a.runs) {
            if (run.n == 5) normal_run<5>(col, val, run.rows, v.data(), out.data());
            else if (run.n == 3) normal_run<3>(col, val, run.rows, v.data(), out.data());
            else normal_run<2>(col, val, run.rows, v.data(), out.data());
        }
    };
    std::vector<f64> r(cols, 0.0), z(cols), p(cols), q(cols);
    for (const Row& row : rows) for (u32 k = 0; k < row.n; ++k) r[row.e[k].col] += row.e[k].val * row.rhs;   // Aᵀb
    normal(x, q);
    f64 bnorm = 0.0;
    for (u32 i = 0; i < cols; ++i) { bnorm += r[i] * r[i]; r[i] -= q[i]; }
    if (bnorm <= 0.0) bnorm = 1.0;
    for (u32 i = 0; i < cols; ++i) { z[i] = r[i] * diag[i]; p[i] = z[i]; }
    f64 rz = 0.0;
    for (u32 i = 0; i < cols; ++i) rz += r[i] * z[i];
    const u32 maxIter = std::min<u32>(2000u, cols * 4u + 50u);
    for (u32 it = 0; it < maxIter; ++it) {
        normal(p, q);
        f64 pq = 0.0;
        for (u32 i = 0; i < cols; ++i) pq += p[i] * q[i];
        if (std::fabs(pq) < 1e-300) break;
        const f64 step = rz / pq;
        f64 rr = 0.0;
        for (u32 i = 0; i < cols; ++i) { x[i] += step * p[i]; r[i] -= step * q[i]; rr += r[i] * r[i]; }
        if (rr <= 1e-20 * bnorm) break;
        f64 rz2 = 0.0;
        for (u32 i = 0; i < cols; ++i) { z[i] = r[i] * diag[i]; rz2 += r[i] * z[i]; }
        const f64 beta = rz2 / rz;
        rz = rz2;
        for (u32 i = 0; i < cols; ++i) p[i] = z[i] + beta * p[i];
    }
}

/// Baricêntricas de `p` no triângulo (a, b, c); false = degenerado.
bool barycentric(Vec2 a, Vec2 b, Vec2 c, Vec2 p, f32& u, f32& v, f32& w) noexcept {
    const f32 d = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
    if (std::fabs(d) < 1e-12f) return false;
    u = ((b.y - c.y) * (p.x - c.x) + (c.x - b.x) * (p.y - c.y)) / d;
    v = ((c.y - a.y) * (p.x - c.x) + (a.x - c.x) * (p.y - c.y)) / d;
    w = 1.0f - u - v;
    return true;
}

/// Triângulo da malha (pontos `pts`) que contém `p`, ou o mais perto.
i32 locate(const Mesh& m, const std::vector<Vec2>& pts, Vec2 p, f32 bc[3], bool* inside) noexcept {
    i32 best = -1;
    f32 bestScore = -1e30f;
    for (u32 t = 0; t * 3 + 2 < m.tris.size(); ++t) {
        f32 u, v, w;
        if (!barycentric(pts[m.tris[t * 3]], pts[m.tris[t * 3 + 1]], pts[m.tris[t * 3 + 2]], p, u, v, w)) continue;
        const f32 score = std::min({u, v, w});
        if (score > bestScore) {
            bestScore = score;
            best = static_cast<i32>(t);
            bc[0] = u; bc[1] = v; bc[2] = w;
        }
    }
    if (inside) *inside = bestScore >= -1e-4f;
    return best;
}

/// Peso da região de um pino: 1 no pino, 0 a partir do raio (suave).
f32 falloff(f32 d, f32 radius) noexcept {
    if (!(radius > 0.0f) || !std::isfinite(d)) return 0.0f;
    const f32 x = d / radius;
    if (x >= 1.0f) return 0.0f;
    const f32 k = 1.0f - x * x;
    return k * k;
}

Vec2 tri_center(const Mesh& m, u32 t) noexcept {
    const Vec2 a = m.rest[m.tris[t * 3]], b = m.rest[m.tris[t * 3 + 1]], c = m.rest[m.tris[t * 3 + 2]];
    return Vec2{(a.x + b.x + c.x) / 3.0f, (a.y + b.y + c.y) / 3.0f};
}

} // namespace

void build_mesh(f32 width, f32 height, u32 triangles, f32 expansion, Mesh& out,
                const u8* occupancy, u32 ow, u32 oh) {
    out = Mesh{};
    width = std::max(1.0f, std::isfinite(width) ? width : 1.0f);
    height = std::max(1.0f, std::isfinite(height) ? height : 1.0f);
    expansion = std::clamp(std::isfinite(expansion) ? expansion : 0.0f, 0.0f, 1000.0f);
    triangles = std::clamp(triangles, 8u, 4000u);
    const f32 W = width + 2.0f * expansion, H = height + 2.0f * expansion;
    // 2·cols·rows ≈ triangles com células quase quadradas.
    const f32 cell = std::sqrt(W * H / (static_cast<f32>(triangles) * 0.5f));
    const u32 cols = std::clamp(static_cast<u32>(std::lround(W / cell)), 1u, 128u);
    const u32 rows = std::clamp(static_cast<u32>(std::lround(H / cell)), 1u, 128u);
    std::vector<i32> remap((cols + 1) * (rows + 1), -1);
    auto keep = [&](u32 c, u32 r) {
        if (!occupancy || !ow || !oh) return true;
        // Célula da malha → janela na ocupação (com uma célula de folga).
        const f32 x0 = (c * W / cols - expansion) / width, x1 = ((c + 1) * W / cols - expansion) / width;
        const f32 y0 = (r * H / rows - expansion) / height, y1 = ((r + 1) * H / rows - expansion) / height;
        const i32 ox0 = std::max(0, static_cast<i32>(std::floor(x0 * ow)) - 1), ox1 = std::min(static_cast<i32>(ow) - 1, static_cast<i32>(std::ceil(x1 * ow)));
        const i32 oy0 = std::max(0, static_cast<i32>(std::floor(y0 * oh)) - 1), oy1 = std::min(static_cast<i32>(oh) - 1, static_cast<i32>(std::ceil(y1 * oh)));
        for (i32 y = oy0; y <= oy1; ++y)
            for (i32 x = ox0; x <= ox1; ++x)
                if (occupancy[static_cast<usize>(y) * ow + x]) return true;
        return false;
    };
    auto vertex = [&](u32 c, u32 r) -> u32 {
        i32& slot = remap[r * (cols + 1) + c];
        if (slot < 0) {
            slot = static_cast<i32>(out.rest.size());
            out.rest.push_back(Vec2{c * W / cols - expansion, r * H / rows - expansion});
        }
        return static_cast<u32>(slot);
    };
    for (u32 r = 0; r < rows; ++r)
        for (u32 c = 0; c < cols; ++c) {
            if (!keep(c, r)) continue;
            const u32 a = vertex(c, r), b = vertex(c + 1, r), d = vertex(c, r + 1), e = vertex(c + 1, r + 1);
            // Diagonal alternada: a malha não tem direção preferida ao dobrar.
            if ((r + c) & 1u) out.tris.insert(out.tris.end(), {a, b, e, a, e, d});
            else out.tris.insert(out.tris.end(), {a, b, d, b, e, d});
        }
}

static void solve_deform(const Mesh& mesh, const std::vector<Pin>& pins, f32 rigidity, std::vector<Vec2>& out) {
    out = mesh.rest;
    const u32 n = static_cast<u32>(mesh.rest.size());
    if (!n || mesh.tris.empty() || pins.empty()) return;

    // Partes da malha: o contorno pode deixar pedaços soltos (braço, letra,
    // objeto separado). Cada parte só obedece aos pinos dela; sem isso, uma
    // parte sem pino (ou com um só) ficava no chute inicial — o giro rígido
    // de TODOS os pinos — e inclinava junto quando um pino de outra parte
    // andava (o sistema não tem equação que a tire de lá).
    std::vector<u32> part(n);
    for (u32 i = 0; i < n; ++i) part[i] = i;
    auto root = [&](u32 i) {
        while (part[i] != i) { part[i] = part[part[i]]; i = part[i]; }
        return i;
    };
    for (usize t = 0; t + 2 < mesh.tris.size(); t += 3)
        for (int k = 1; k < 3; ++k) {
            const u32 a = root(mesh.tris[t]), b = root(mesh.tris[t + k]);
            if (a != b) part[b] = a;
        }
    for (u32 i = 0; i < n; ++i) part[i] = root(i);

    // Pinos: triângulo e baricêntricas no repouso, e a parte de cada um.
    // Só os de POSIÇÃO prendem; goma e dobra mudam os triângulos em volta.
    struct Bound { u32 v[3]; f32 b[3]; Vec2 rest; Vec2 target; u32 part; };
    std::vector<Bound> bound;
    const u32 ntriAll = static_cast<u32>(mesh.tris.size() / 3);
    std::vector<f64> triW;     // peso das equações do triângulo (goma)
    std::vector<f64> triRot;   // giro a mais do triângulo (dobra), radianos
    std::vector<u8> bentPart(n, 0);
    for (const Pin& p : pins) {
        if (p.type == kPinStarch && p.amount > 0.0f && p.radius > 0.0f) {
            if (triW.empty()) triW.assign(ntriAll, 1.0);
            for (u32 t = 0; t < ntriAll; ++t)
                triW[t] += 12.0 * std::min(1.0f, p.amount) * falloff((tri_center(mesh, t) - p.rest).length(), p.radius);
        } else if (p.type == kPinBend && std::fabs(p.angle) > 1e-5f && p.radius > 0.0f && std::isfinite(p.angle)) {
            if (triRot.empty()) triRot.assign(ntriAll, 0.0);
            for (u32 t = 0; t < ntriAll; ++t) {
                const f32 k = falloff((tri_center(mesh, t) - p.rest).length(), p.radius);
                if (k <= 0.0f) continue;
                triRot[t] += static_cast<f64>(p.angle) * k;
                bentPart[part[mesh.tris[t * 3]]] = 1;
            }
        }
    }
    for (const Pin& p : pins) {
        if (p.type != kPinPosition) continue;
        f32 bc[3];
        const i32 t = locate(mesh, mesh.rest, p.rest, bc, nullptr);
        if (t < 0) continue;
        Bound b;
        for (int k = 0; k < 3; ++k) { b.v[k] = mesh.tris[static_cast<u32>(t) * 3 + k]; b.b[k] = bc[k]; }
        b.rest = p.rest;
        b.target = p.pos;
        b.part = part[b.v[0]];
        bound.push_back(b);
    }
    // Parte dobrada sem pino de posição: gira em volta do próprio pino de dobra.
    for (const Pin& p : pins) {
        if (p.type != kPinBend || triRot.empty()) continue;
        f32 bc[3];
        const i32 t = locate(mesh, mesh.rest, p.rest, bc, nullptr);
        if (t < 0) continue;
        const u32 pt = part[mesh.tris[static_cast<u32>(t) * 3]];
        if (!bentPart[pt] || std::any_of(bound.begin(), bound.end(), [&](const Bound& b) { return b.part == pt; })) continue;
        Bound b;
        for (int k = 0; k < 3; ++k) { b.v[k] = mesh.tris[static_cast<u32>(t) * 3 + k]; b.b[k] = bc[k]; }
        b.rest = p.rest;
        b.target = p.rest;
        b.part = pt;
        bound.push_back(b);
    }
    if (bound.empty()) return;

    // Melhor movimento rígido dos pinos de cada parte (rotação + translação):
    // com 1 pino é só translação, sem pino a parte fica em repouso. É o chute
    // do solver e o alvo da rigidez.
    struct Fit { Vec2 cr{}, cp{}; f64 cs = 1.0, sn = 0.0; u32 count = 0; };
    std::vector<Fit> fit(n);   // indexado pela raiz da parte
    for (const Bound& b : bound) {
        Fit& f = fit[b.part];
        f.cr.x += b.rest.x; f.cr.y += b.rest.y; f.cp.x += b.target.x; f.cp.y += b.target.y;
        ++f.count;
    }
    bool solve = false;
    for (u32 r = 0; r < n; ++r) {
        Fit& f = fit[r];
        if (!f.count) continue;
        f.cr.x /= f.count; f.cr.y /= f.count; f.cp.x /= f.count; f.cp.y /= f.count;
        f64 sa = 0.0, sb = 0.0;
        for (const Bound& b : bound) {
            if (b.part != r) continue;
            const f64 rx = b.rest.x - f.cr.x, ry = b.rest.y - f.cr.y, qx = b.target.x - f.cp.x, qy = b.target.y - f.cp.y;
            sa += rx * qx + ry * qy;
            sb += rx * qy - ry * qx;
        }
        const f64 ang = (std::fabs(sa) + std::fabs(sb)) > 1e-9 ? std::atan2(sb, sa) : 0.0;
        f.cs = std::cos(ang);
        f.sn = std::sin(ang);
        solve |= f.count >= 2 || bentPart[r];
    }
    std::vector<Vec2> rigidOut(n);
    for (u32 i = 0; i < n; ++i) {
        const Fit& f = fit[part[i]];
        if (!f.count) { rigidOut[i] = mesh.rest[i]; continue; }
        const f64 x = mesh.rest[i].x - f.cr.x, y = mesh.rest[i].y - f.cr.y;
        rigidOut[i] = Vec2{static_cast<f32>(f.cs * x - f.sn * y + f.cp.x), static_cast<f32>(f.sn * x + f.cs * y + f.cp.y)};
    }
    if (!solve || rigidity >= 0.999f) { out = rigidOut; return; }

    const f64 kPin = 1000.0;
    const u32 ntri = static_cast<u32>(mesh.tris.size() / 3);

    // Passo 1: similaridade (x e y acoplados). Incógnitas 2i (x), 2i+1 (y).
    std::vector<Row> rows;
    rows.reserve(ntri * 6 + bound.size() * 2);
    for (u32 t = 0; t < ntri; ++t) {
        const u32* tv = &mesh.tris[t * 3];
        for (int k = 0; k < 3; ++k) {
            const u32 vi = tv[(k + 1) % 3], vj = tv[(k + 2) % 3], vk = tv[k];
            const Vec2 pi = mesh.rest[vi], pj = mesh.rest[vj], pk = mesh.rest[vk];
            const f64 dx = pj.x - pi.x, dy = pj.y - pi.y, len2 = dx * dx + dy * dy;
            if (len2 < 1e-12) continue;
            const f64 ex = pk.x - pi.x, ey = pk.y - pi.y;
            const f64 x = (ex * dx + ey * dy) / len2;        // ao longo da aresta
            const f64 y = (ey * dx - ex * dy) / len2;        // na perpendicular R(d) = (−dy, dx)
            Row rx;   // vk.x − vi.x − x(vj.x − vi.x) + y(vj.y − vi.y) = 0
            rx.e[0] = {2 * vk, 1.0}; rx.e[1] = {2 * vi, -1.0 + x}; rx.e[2] = {2 * vj, -x};
            rx.e[3] = {2 * vj + 1, y}; rx.e[4] = {2 * vi + 1, -y}; rx.n = 5;
            Row ry;   // vk.y − vi.y − x(vj.y − vi.y) − y(vj.x − vi.x) = 0
            ry.e[0] = {2 * vk + 1, 1.0}; ry.e[1] = {2 * vi + 1, -1.0 + x}; ry.e[2] = {2 * vj + 1, -x};
            ry.e[3] = {2 * vj, -y}; ry.e[4] = {2 * vi, y}; ry.n = 5;
            if (!triW.empty() && triW[t] != 1.0) {
                for (u32 k2 = 0; k2 < rx.n; ++k2) rx.e[k2].val *= triW[t];
                for (u32 k2 = 0; k2 < ry.n; ++k2) ry.e[k2].val *= triW[t];
            }
            rows.push_back(rx);
            rows.push_back(ry);
        }
    }
    for (const Bound& b : bound) {
        Row rx, ry;
        for (int k = 0; k < 3; ++k) {
            rx.e[k] = {2 * b.v[k], kPin * b.b[k]};
            ry.e[k] = {2 * b.v[k] + 1, kPin * b.b[k]};
        }
        rx.n = ry.n = 3;
        rx.rhs = kPin * b.target.x;
        ry.rhs = kPin * b.target.y;
        rows.push_back(rx);
        rows.push_back(ry);
    }
    std::vector<f64> x(2 * n);
    for (u32 i = 0; i < n; ++i) { x[2 * i] = rigidOut[i].x; x[2 * i + 1] = rigidOut[i].y; }
    solve_lsq(rows, 2 * n, x);

    // Passo 2: cada triângulo vira cópia rígida do repouso; as arestas seguem.
    rows.clear();
    for (u32 t = 0; t < ntri; ++t) {
        const u32* tv = &mesh.tris[t * 3];
        Vec2 rc{}, qc{};
        Vec2 q[3];
        for (int k = 0; k < 3; ++k) {
            q[k] = Vec2{static_cast<f32>(x[2 * tv[k]]), static_cast<f32>(x[2 * tv[k] + 1])};
            rc.x += mesh.rest[tv[k]].x / 3.0f; rc.y += mesh.rest[tv[k]].y / 3.0f;
            qc.x += q[k].x / 3.0f; qc.y += q[k].y / 3.0f;
        }
        f64 a = 0.0, b = 0.0;
        for (int k = 0; k < 3; ++k) {
            const f64 px = mesh.rest[tv[k]].x - rc.x, py = mesh.rest[tv[k]].y - rc.y;
            const f64 qx = q[k].x - qc.x, qy = q[k].y - qc.y;
            a += px * qx + py * qy;
            b += px * qy - py * qx;
        }
        const f64 th = ((std::fabs(a) + std::fabs(b)) > 1e-12 ? std::atan2(b, a) : 0.0) + (triRot.empty() ? 0.0 : triRot[t]);
        const f64 wt = triW.empty() ? 1.0 : triW[t];
        const f64 c = std::cos(th), s = std::sin(th);
        Vec2 f[3];
        for (int k = 0; k < 3; ++k) {
            const f64 px = mesh.rest[tv[k]].x - rc.x, py = mesh.rest[tv[k]].y - rc.y;
            f[k] = Vec2{static_cast<f32>(c * px - s * py + qc.x), static_cast<f32>(s * px + c * py + qc.y)};
        }
        for (int k = 0; k < 3; ++k) {
            const u32 i = tv[k], j = tv[(k + 1) % 3];
            const Vec2 fi = f[k], fj = f[(k + 1) % 3];
            Row rx, ry;
            rx.e[0] = {2 * i, wt}; rx.e[1] = {2 * j, -wt}; rx.n = 2; rx.rhs = wt * (fi.x - fj.x);
            ry.e[0] = {2 * i + 1, wt}; ry.e[1] = {2 * j + 1, -wt}; ry.n = 2; ry.rhs = wt * (fi.y - fj.y);
            rows.push_back(rx);
            rows.push_back(ry);
        }
    }
    for (const Bound& b : bound) {
        Row rx, ry;
        for (int k = 0; k < 3; ++k) {
            rx.e[k] = {2 * b.v[k], kPin * b.b[k]};
            ry.e[k] = {2 * b.v[k] + 1, kPin * b.b[k]};
        }
        rx.n = ry.n = 3;
        rx.rhs = kPin * b.target.x;
        ry.rhs = kPin * b.target.y;
        rows.push_back(rx);
        rows.push_back(ry);
    }
    solve_lsq(rows, 2 * n, x);
    // Partes com menos de dois pinos não têm deformação: o movimento rígido.
    for (u32 i = 0; i < n; ++i)
        if (fit[part[i]].count < 2 && !bentPart[part[i]]) { x[2 * i] = rigidOut[i].x; x[2 * i + 1] = rigidOut[i].y; }

    const f32 r = std::clamp(std::isfinite(rigidity) ? rigidity : 0.0f, 0.0f, 1.0f);
    for (u32 i = 0; i < n; ++i) {
        const Vec2 a{static_cast<f32>(x[2 * i]), static_cast<f32>(x[2 * i + 1])};
        out[i] = std::isfinite(a.x) && std::isfinite(a.y)
            ? Vec2{a.x + (rigidOut[i].x - a.x) * r, a.y + (rigidOut[i].y - a.y) * r}
            : rigidOut[i];
    }
}

/// Pose parada, quadro redesenhado e palco + render no mesmo instante pedem a mesma
/// conta: as últimas ficam guardadas e só valem com as entradas idênticas.
void deform(const Mesh& mesh, const std::vector<Pin>& pins, f32 rigidity, std::vector<Vec2>& out) {
    struct Solved { Mesh mesh; std::vector<Pin> pins; f32 rigidity = 0.0f; std::vector<Vec2> out; };
    static std::mutex guard;
    static std::array<std::shared_ptr<const Solved>, 8> recent;
    static u32 next = 0;
    const auto same_point = [](const Vec2& a, const Vec2& b) { return a.x == b.x && a.y == b.y; };
    const auto same_pin = [&](const Pin& a, const Pin& b) {
        return same_point(a.rest, b.rest) && same_point(a.pos, b.pos) && a.type == b.type && a.angle == b.angle
            && a.amount == b.amount && a.radius == b.radius;
    };
    std::array<std::shared_ptr<const Solved>, 8> known;
    {
        std::lock_guard<std::mutex> lock(guard);
        known = recent;
    }
    for (const auto& s : known)
        if (s && s->rigidity == rigidity && std::equal(s->pins.begin(), s->pins.end(), pins.begin(), pins.end(), same_pin)
            && s->mesh.tris == mesh.tris
            && std::equal(s->mesh.rest.begin(), s->mesh.rest.end(), mesh.rest.begin(), mesh.rest.end(), same_point)) {
            out = s->out;
            return;
        }
    solve_deform(mesh, pins, rigidity, out);
    auto solved = std::make_shared<const Solved>(Solved{mesh, pins, rigidity, out});
    std::lock_guard<std::mutex> lock(guard);
    recent[next++ % recent.size()] = std::move(solved);
}

bool outline_cells(const f32* rows, std::vector<u8>& cells) {
    cells.assign(kOutline * kOutline, 0);
    bool any = false;
    for (u32 y = 0; y < kOutline; ++y) {
        const f32 r = rows ? rows[y] : 0.0f;
        // Above 2^23, adding .5f to an odd exact mask can round up and erase a long run of set bits.
        const u32 bits = std::isfinite(r) && r > 0.0f
            ? static_cast<u32>(std::round(std::min(r, 16777215.0f))) : 0u;
        for (u32 x = 0; x < kOutline; ++x) {
            const u8 on = (bits >> x) & 1u ? 1 : 0;
            cells[y * kOutline + x] = on;
            any |= on != 0;
        }
    }
    return any;
}

void outline_rows(const f32* coverage, u32 w, u32 h, f32 threshold, f32* rows) {
    for (u32 y = 0; y < kOutline; ++y) rows[y] = 0.0f;
    if (!coverage || !w || !h) return;
    u32 bits[kOutline] = {};
    for (u32 py = 0; py < h; ++py) {
        const u32 cy = std::min(kOutline - 1, py * kOutline / h);
        for (u32 px = 0; px < w; ++px)
            if (coverage[static_cast<usize>(py) * w + px] > threshold) bits[cy] |= 1u << std::min(kOutline - 1, px * kOutline / w);
    }
    for (u32 y = 0; y < kOutline; ++y) rows[y] = static_cast<f32>(bits[y]);
}

bool rest_point(const Mesh& mesh, const std::vector<Vec2>& deformed, Vec2 p, Vec2& rest) noexcept {
    rest = p;
    if (deformed.size() != mesh.rest.size() || mesh.tris.empty()) return false;
    f32 bc[3];
    bool inside = false;
    const i32 t = locate(mesh, deformed, p, bc, &inside);
    if (t < 0 || !inside) return false;
    rest = Vec2{0, 0};
    for (int k = 0; k < 3; ++k) {
        const Vec2 r = mesh.rest[mesh.tris[static_cast<u32>(t) * 3 + k]];
        rest.x += bc[k] * r.x;
        rest.y += bc[k] * r.y;
    }
    return true;
}

// =============================================================================
//  Rig (1.1.6): ordem das sobreposições, balanço (física das cadeias) e os
//  parâmetros do rig. Render (PuppetEffect) e palco (EnginePuppet) chamam as
//  MESMAS funções: o que o palco mostra é o que exporta.
// =============================================================================

void draw_order(const Mesh& mesh, const std::vector<Pin>& pins, std::vector<u32>& order) {
    order.clear();
    bool any = false;
    for (const Pin& p : pins) any |= p.type == kPinOverlap && p.radius > 0.0f && p.amount != 0.0f && std::isfinite(p.amount);
    if (!any) return;
    const u32 ntri = static_cast<u32>(mesh.tris.size() / 3);
    std::vector<f32> depth(ntri, 0.0f);
    for (const Pin& p : pins) {
        if (p.type != kPinOverlap || !(p.radius > 0.0f) || !std::isfinite(p.amount)) continue;
        for (u32 t = 0; t < ntri; ++t) depth[t] += p.amount * falloff((tri_center(mesh, t) - p.rest).length(), p.radius);
    }
    order.resize(ntri);
    std::iota(order.begin(), order.end(), 0u);
    // Estável: triângulos da mesma profundidade mantêm a ordem da malha.
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) { return depth[a] < depth[b]; });
}

SwayParams sway_preset(u32 preset) noexcept {
    SwayParams p;   // Médio
    if (preset == kPresetLight) {
        p.stiffness = 35.0f; p.damping = 18.0f; p.gravity = 15.0f; p.speed = 120.0f; p.strength = 120.0f;
        p.wave = 25.0f; p.tipWeight = 15.0f; p.randomness = 30.0f;
    } else if (preset == kPresetHeavy) {
        p.stiffness = 75.0f; p.damping = 50.0f; p.gravity = 60.0f; p.speed = 80.0f; p.strength = 80.0f;
        p.wave = 0.0f; p.tipWeight = 75.0f; p.randomness = 10.0f;
    }
    return p;
}

bool chain_field_range(u32 field, f32& lo, f32& hi) noexcept {
    lo = 0.0f; hi = 100.0f;
    switch (field) {
        case kChainStiffness: case kChainDamping: case kChainWave: case kChainTipWeight: case kChainRandomness: return true;
        case kChainGravity: case kChainWind: lo = -100.0f; return true;
        case kChainSpeed: lo = 10.0f; hi = 400.0f; return true;
        case kChainStrength: hi = 200.0f; return true;
        case kChainSeed: hi = 9999.0f; return true;
        case kChainAuto: case kChainLockRoot: case kChainOn: hi = 1.0f; return true;
        case kChainPreset: hi = static_cast<f32>(kPresetCount - 1); return true;
        case kChainCount: hi = static_cast<f32>(kMaxChainPins); return true;
        default: return false;
    }
}

f32 pack_chain_pins(const u32* pins, u32 count, u32 half) noexcept {
    u32 bits = 0;
    for (u32 k = 0; k < 4; ++k) {
        const u32 i = half * 4 + k;
        if (i >= count || i >= kMaxChainPins) break;
        bits |= (pins[i] & 31u) << (5 * k);
    }
    return static_cast<f32>(bits);
}

void unpack_chain_pins(f32 a, f32 b, u32 count, u32* pins) noexcept {
    const u32 ba = std::isfinite(a) && a > 0.0f ? static_cast<u32>(std::lround(std::min(a, 1048575.0f))) : 0u;
    const u32 bb = std::isfinite(b) && b > 0.0f ? static_cast<u32>(std::lround(std::min(b, 1048575.0f))) : 0u;
    for (u32 i = 0; i < std::min(count, kMaxChainPins); ++i) pins[i] = ((i < 4 ? ba : bb) >> (5 * (i % 4))) & 31u;
}

void rig_offsets(const std::vector<PuppetRigParam>& rig, const f32* values, u32 count, Vec2 delta[kMaxPins],
                 f32 angle[kMaxPins]) noexcept {
    for (u32 i = 0; i < kMaxPins; ++i) { delta[i] = Vec2{}; angle[i] = 0.0f; }
    if (!values) return;
    for (u32 p = 0; p < std::min<u32>(count, static_cast<u32>(rig.size())); ++p) {
        const f32 v = std::isfinite(values[p]) ? std::clamp(values[p], -1.0f, 1.0f) : 0.0f;
        if (v == 0.0f) continue;
        const auto& keys = v > 0.0f ? rig[p].high : rig[p].low;
        const f32 f = std::fabs(v);
        for (const PuppetPoseKey& k : keys) {
            if (k.pin >= kMaxPins || !std::isfinite(k.delta.x) || !std::isfinite(k.delta.y) || !std::isfinite(k.angle)) continue;
            delta[k.pin] += k.delta * f;
            angle[k.pin] += k.angle * f;
        }
    }
}

namespace {

// --- Balanço ------------------------------------------------------------------

constexpr f64 kSwayPreRollSeconds = 2.0;   ///< assentar antes do início (entrada parada)
constexpr usize kSwayCacheEntries = 24;
constexpr usize kSwayMaxFrames = 36000;    ///< 20 min a 30 qps por camada

u64 mix64(u64 h, u64 v) noexcept { return (h ^ v) * 1099511628211ull; }
u64 mixf(u64 h, f32 v) noexcept { u32 b; std::memcpy(&b, &v, 4); return mix64(h, b); }

/// Número fixo de −1..1 para (semente, a, b).
f32 hash11(u32 seed, u32 a, u32 b) noexcept {
    u32 x = seed * 0x9E3779B1u ^ (a + 0x7F4A7C15u) * 0x85EBCA6Bu ^ (b + 0x165667B1u) * 0xC2B2AE35u;
    x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16;
    return static_cast<f32>(x & 0xFFFFFFu) / 8388607.5f - 1.0f;
}

/// Ruído suave 1D (valor interpolado): rajadas do vento.
f32 noise1(f64 x, u32 seed) noexcept {
    const f64 f = std::floor(x);
    const i64 i = static_cast<i64>(f);
    const f32 t = static_cast<f32>(x - f), s = t * t * (3.0f - 2.0f * t);
    const f32 a = hash11(seed, static_cast<u32>(i), 77u), b = hash11(seed, static_cast<u32>(i + 1), 77u);
    return a + (b - a) * s;
}

struct Particle { Vec2 x, xp; };

/// Constantes de uma cadeia (derivadas das réguas).
struct ChainRun {
    u32 n = 0;
    f32 speed = 1.0f, strength = 1.0f, zeta = 0.3f;
    f32 omega[kMaxChainPins]{}, mass[kMaxChainPins]{}, phase[kMaxChainPins]{};
    f32 gravity = 0.0f, wind = 0.0f, wave = 0.0f, autoAmp = 0.0f, autoPhase = 0.0f;
    u32 seed = 1;
    bool lockRoot = true;
    /// Cadeia "pai": a raiz desta é um pino (não a raiz) de outra cadeia — a
    /// folha no galho. A cadeia inteira anda junto com aquele pino simulado e a
    /// raiz fica presa nele. −1 = sem pai.
    i32 parent = -1;
    u32 parentIndex = 0;
};

ChainRun chain_run(const SwayChain& c, u32 index) noexcept {
    ChainRun r;
    const SwayParams& p = c.p;
    auto fin = [](f32 v, f32 d) { return std::isfinite(v) ? v : d; };
    r.n = std::min(c.count, kMaxChainPins);
    r.speed = std::clamp(fin(p.speed, 100.0f), 10.0f, 400.0f) / 100.0f;
    r.strength = std::clamp(fin(p.strength, 100.0f), 0.0f, 200.0f) / 100.0f;
    const f32 stiff = std::clamp(fin(p.stiffness, 55.0f), 0.0f, 100.0f) / 100.0f;
    const f32 hz = 0.35f + 4.65f * stiff * std::sqrt(stiff);
    // Elos em série somam o balanço: amortecimento mais forte por elo
    // (Médio = 0,44) para a cadeia parar com um ou dois vaivéns.
    r.zeta = 0.06f + 1.25f * std::clamp(fin(p.damping, 30.0f), 0.0f, 100.0f) / 100.0f;
    const f32 rnd = std::clamp(fin(p.randomness, 20.0f), 0.0f, 100.0f) / 100.0f;
    const f32 tip = std::clamp(fin(p.tipWeight, 40.0f), 0.0f, 100.0f) / 100.0f;
    r.seed = p.seed * 2654435761u + index * 97u + 1u;
    for (u32 i = 0; i < r.n; ++i) {
        const f32 u = r.n > 1 ? static_cast<f32>(i) / static_cast<f32>(r.n - 1) : 0.0f;
        r.omega[i] = 2.0f * kPi * hz * (1.0f + 0.35f * rnd * hash11(r.seed, i, 1u));
        r.mass[i] = 1.0f + 3.0f * tip * u * u;
        r.phase[i] = rnd * kPi * hash11(r.seed, i, 2u);
    }
    r.gravity = std::clamp(fin(p.gravity, 30.0f), -100.0f, 100.0f) / 100.0f;
    r.wind = std::clamp(fin(p.wind, 0.0f), -100.0f, 100.0f) / 100.0f;
    r.wave = std::clamp(fin(p.wave, 10.0f), 0.0f, 100.0f) / 100.0f;
    r.autoAmp = p.autoSway ? 1.0f : 0.0f;
    r.autoPhase = 2.0f * kPi * (0.5f + 0.5f * hash11(r.seed, 9u, 3u));
    r.lockRoot = p.lockRoot;
    return r;
}

Vec2 apply_m(const f32* m, Vec2 p) noexcept { return Vec2{m[0] * p.x + m[2] * p.y + m[4], m[1] * p.x + m[3] * p.y + m[5]}; }
Vec2 apply_lin(const f32* m, Vec2 p) noexcept { return Vec2{m[0] * p.x + m[2] * p.y, m[1] * p.x + m[3] * p.y}; }
Vec2 unapply_lin(const f32* m, Vec2 p) noexcept {
    const f32 det = m[0] * m[3] - m[2] * m[1];
    if (!std::isfinite(det) || std::fabs(det) < 1e-12f) return p;
    return Vec2{(m[3] * p.x - m[2] * p.y) / det, (-m[1] * p.x + m[0] * p.y) / det};
}
Vec2 normalized(Vec2 v, Vec2 fallback) noexcept {
    const f32 l = v.length();
    return l > 1e-6f && std::isfinite(l) ? v / l : fallback;
}

/// Entrada do instante: quadro `a` → `b` na fração `t`.
void lerp_frame(const SwayFrame& a, const SwayFrame& b, f32 t, SwayFrame& out) noexcept {
    for (int k = 0; k < 6; ++k) out.m[k] = a.m[k] + (b.m[k] - a.m[k]) * t;
    for (u32 i = 0; i < kMaxPins; ++i) out.pins[i] = a.pins[i] + (b.pins[i] - a.pins[i]) * t;
}

/// Um passo da cadeia até o instante `sec` (s desde o início da camada) com a
/// entrada `in` desse instante. `h` = passo real (s).
void chain_step(const SwayChain& c, const ChainRun& r, const SwayFrame& in, f64 sec, f64 h, Particle* pt,
                Vec2 carry = {}) noexcept {
    const u32 n = r.n;
    if (n < 2) return;
    Vec2 w[kMaxChainPins];
    // `carry`: quanto o pino da raiz andou na cadeia pai (mundo).
    for (u32 i = 0; i < n; ++i) w[i] = apply_m(in.m, in.pins[c.pins[i] % kMaxPins]) + carry;
    f32 length = 0.0f;
    for (u32 i = 1; i < n; ++i) length += (w[i] - w[i - 1]).length();
    length = std::max(length, 1.0f);
    const f32 hs = static_cast<f32>(h) * r.speed;
    const f64 tau = sec * r.speed;
    // Gravidade relativa ao desenho: o "para baixo" da camada já é a pose
    // desenhada; girar a camada faz a cadeia procurar o baixo do mundo.
    const Vec2 layerDown = normalized(apply_lin(in.m, Vec2{0.0f, 1.0f}), Vec2{0.0f, 1.0f});
    const Vec2 grav = (Vec2{0.0f, 1.0f} - layerDown) * (r.gravity * 30.0f * length);
    const f32 gust = 0.6f + 0.4f * noise1(tau * 0.7, r.seed);
    const Vec2 wind{r.wind * 18.0f * length * gust, r.wind * 3.0f * length * noise1(tau * 1.7 + 11.0, r.seed)};
    const Vec2 chainDir = normalized(w[n - 1] - w[0], Vec2{0.0f, 1.0f});
    const Vec2 chainNrm{-chainDir.y, chainDir.x};
    const f32 idle = r.autoAmp * 10.0f * length
        * (std::sin(static_cast<f32>(2.0 * kPi * 0.45 * tau) + r.autoPhase)
           + 0.35f * std::sin(static_cast<f32>(2.0 * kPi * 1.1 * tau) + 1.7f + r.autoPhase));
    Particle before[kMaxChainPins];
    for (u32 i = 0; i < n; ++i) before[i] = pt[i];
    // Raiz: presa ao alvo (cinemática) ou numa mola bem dura.
    const bool locked = r.lockRoot || r.parent >= 0;
    if (locked) {
        pt[0].xp = pt[0].x;
        pt[0].x = w[0];
    }
    const f32 inv = 1.0f / std::max(hs, 1e-6f);
    for (u32 i = locked ? 1u : 0u; i < n; ++i) {
        const f32 u = static_cast<f32>(i) / static_cast<f32>(n - 1);
        const Particle& p = before[i];
        const Vec2 goal = i == 0 ? w[0] : before[i - 1].x + (w[i] - w[i - 1]);
        const f32 om = i == 0 ? r.omega[0] * 2.5f : r.omega[i];
        const f32 m = i == 0 ? 1.0f : r.mass[i];
        const Vec2 v = (p.x - p.xp) * inv;
        const Vec2 vParent = i == 0 ? Vec2{} : (before[i - 1].x - before[i - 1].xp) * inv;
        Vec2 a = (goal - p.x) * (om * om / m) - (v - vParent) * (2.0f * r.zeta * om / m);
        const f32 drive = i == 0 ? 0.3f : 1.0f;
        a += grav * drive;
        a += wind * (u * drive / m);
        const Vec2 seg = normalized(w[i] - w[i == 0 ? 0 : i - 1], chainDir);
        const Vec2 nrm{-seg.y, seg.x};
        a += nrm * (r.wave * 9.0f * length * u
                    * std::sin(static_cast<f32>(2.0 * kPi * 0.9 * tau) - 1.4f * static_cast<f32>(i) + r.phase[i]) / m);
        a += chainNrm * (idle * std::pow(u, 1.2f) * drive / m);
        Vec2 nx = p.x + (p.x - p.xp) + a * (hs * hs);
        if (!std::isfinite(nx.x) || !std::isfinite(nx.y)) nx = goal;
        pt[i].xp = p.x;
        pt[i].x = nx;
    }
    // Comprimento dos segmentos (o cabelo quase não estica).
    for (u32 i = 1; i < n; ++i) {
        const Vec2 d = pt[i].x - pt[i - 1].x;
        const f32 len = d.length(), rest = (w[i] - w[i - 1]).length();
        if (len < 1e-6f || !std::isfinite(len)) continue;
        const Vec2 target = pt[i - 1].x + d * (rest / len);
        pt[i].x += (target - pt[i].x) * 0.8f;
    }
}

u64 frame_sig(const SwayFrame& f, const std::vector<SwayChain>& chains) noexcept {
    u64 h = 1469598103934665603ull;
    for (f32 v : f.m) h = mixf(h, v);
    for (const SwayChain& c : chains)
        for (u32 i = 0; i < std::min(c.count, kMaxChainPins); ++i) {
            h = mixf(h, f.pins[c.pins[i] % kMaxPins].x);
            h = mixf(h, f.pins[c.pins[i] % kMaxPins].y);
        }
    return h;
}

struct SwayCacheEntry {
    u64 hash = 0;
    u64 lastUse = 0;
    std::vector<f32> states;   ///< por quadro: x, y, xp.x, xp.y de cada partícula
    std::vector<u64> sig;      ///< assinatura da entrada de cada quadro
};

std::mutex gSwayMutex;
std::vector<SwayCacheEntry> gSwayCache;
u64 gSwayClock = 0;
u64 gSwaySteps = 0;

} // namespace

void sway_cache_clear() noexcept {
    std::lock_guard<std::mutex> lock(gSwayMutex);
    gSwayCache.clear();
}

u64 sway_steps_simulated() noexcept {
    std::lock_guard<std::mutex> lock(gSwayMutex);
    return gSwaySteps;
}

void sway_offsets(const std::vector<SwayChain>& chains, SwaySampler sample, void* user, i64 first, f64 t, f64 fps,
                  u64 inputHash, Vec2 out[kMaxPins]) {
    for (u32 i = 0; i < kMaxPins; ++i) out[i] = Vec2{};
    if (!sample || chains.empty() || !std::isfinite(t)) return;
    fps = std::isfinite(fps) ? std::clamp(fps, 1.0, 240.0) : 30.0;
    const u32 sub = std::max(1u, static_cast<u32>(std::ceil(240.0 / fps - 1e-9)));
    const f64 h = 1.0 / (fps * sub);
    if (t < static_cast<f64>(first)) return;
    const i64 steps = static_cast<i64>(std::floor((t - static_cast<f64>(first)) * sub + 1e-6));
    const i64 frame = first + steps / sub;
    const u32 rem = static_cast<u32>(steps % sub);
    if (frame - first >= static_cast<i64>(kSwayMaxFrames)) return;   // longe demais: sem balanço

    std::vector<ChainRun> runs;
    u32 particles = 0;
    u64 hash = mix64(inputHash, static_cast<u64>(first));
    hash = mix64(hash, sub);
    hash = mixf(hash, static_cast<f32>(fps));
    for (u32 c = 0; c < chains.size(); ++c) {
        runs.push_back(chain_run(chains[c], c));
        particles += runs.back().n;
        hash = mix64(hash, chains[c].count);
        for (u32 i = 0; i < kMaxChainPins; ++i) hash = mix64(hash, chains[c].pins[i]);
    }
    const u32 stride = particles * 4;
    if (!stride) return;
    // Hierarquia: a raiz de uma cadeia que é pino de outra segue aquela. A
    // ordem de passo põe o pai antes (no máximo kMaxChains níveis; ciclo = sem pai).
    std::vector<u32> base(chains.size(), 0);
    for (u32 c = 1; c < chains.size(); ++c) base[c] = base[c - 1] + runs[c - 1].n;
    for (u32 c = 0; c < chains.size(); ++c) {
        if (runs[c].n < 2) continue;
        const u32 root = chains[c].pins[0];
        for (u32 o = 0; o < chains.size() && runs[c].parent < 0; ++o) {
            if (o == c || runs[o].n < 2) continue;
            for (u32 i = 1; i < runs[o].n; ++i)
                if (chains[o].pins[i] == root) { runs[c].parent = static_cast<i32>(o); runs[c].parentIndex = i; break; }
        }
    }
    std::vector<u32> order;
    {
        std::vector<u8> depth(chains.size(), 0);
        for (u32 c = 0; c < chains.size(); ++c) {
            u32 d = 0;
            for (i32 q = runs[c].parent; q >= 0 && d <= kMaxChains; q = runs[static_cast<u32>(q)].parent) ++d;
            if (d > kMaxChains) { runs[c].parent = -1; d = 0; }   // ciclo
            depth[c] = static_cast<u8>(d);
        }
        for (u32 d = 0; d <= kMaxChains; ++d)
            for (u32 c = 0; c < chains.size(); ++c) if (depth[c] == d) order.push_back(c);
    }
    for (u32 c : order) hash = mix64(hash, static_cast<u64>(runs[c].parent + 1) * 16u + runs[c].parentIndex);

    auto load = [&](const f32* src, std::vector<Particle>& pts) {
        for (u32 k = 0; k < particles; ++k)
            pts[k] = Particle{Vec2{src[k * 4], src[k * 4 + 1]}, Vec2{src[k * 4 + 2], src[k * 4 + 3]}};
    };
    auto save = [&](const std::vector<Particle>& pts, std::vector<f32>& dst) {
        for (const Particle& p : pts) { dst.push_back(p.x.x); dst.push_back(p.x.y); dst.push_back(p.xp.x); dst.push_back(p.xp.y); }
    };
    auto step_all = [&](const SwayFrame& in, f64 sec, std::vector<Particle>& pts) {
        for (u32 c : order) {
            Vec2 carry{};
            if (runs[c].parent >= 0) {
                const u32 o = static_cast<u32>(runs[c].parent), i = runs[c].parentIndex;
                carry = pts[base[o] + i].x - apply_m(in.m, in.pins[chains[o].pins[i] % kMaxPins]);
                if (!std::isfinite(carry.x) || !std::isfinite(carry.y)) carry = Vec2{};
            }
            chain_step(chains[c], runs[c], in, sec, h, pts.data() + base[c], carry);
        }
    };

    std::lock_guard<std::mutex> lock(gSwayMutex);
    SwayCacheEntry* entry = nullptr;
    for (SwayCacheEntry& e : gSwayCache) if (e.hash == hash) { entry = &e; break; }
    SwayFrame fa, fb, mid;
    if (entry && !entry->sig.empty()) {
        // A entrada mudou por fora do hash (pai animado, expressão...)? Confere
        // o último quadro guardado que serve e três no meio; diferente = refaz.
        const i64 last = std::min<i64>(frame - first, static_cast<i64>(entry->sig.size()) - 1);
        bool same = entry->states.size() == entry->sig.size() * stride;
        for (i64 k : {last / 4, last / 2, (last * 3) / 4, last}) {
            if (!same || k < 0) continue;
            sample(user, first + k, fa);
            if (frame_sig(fa, chains) != entry->sig[static_cast<usize>(k)]) same = false;
        }
        if (!same) { entry->sig.clear(); entry->states.clear(); }
    }
    if (!entry) {
        if (gSwayCache.size() >= kSwayCacheEntries) {
            auto oldest = std::min_element(gSwayCache.begin(), gSwayCache.end(),
                                           [](const SwayCacheEntry& a, const SwayCacheEntry& b) { return a.lastUse < b.lastUse; });
            gSwayCache.erase(oldest);
        }
        gSwayCache.emplace_back();
        entry = &gSwayCache.back();
        entry->hash = hash;
    }
    entry->lastUse = ++gSwayClock;

    std::vector<Particle> pts(particles);
    const i64 target = frame - first;
    i64 have = static_cast<i64>(entry->sig.size()) - 1;   // último quadro guardado (relativo ao início)
    if (have < 0) {
        // Começo: a entrada do primeiro quadro, parada, assenta a cadeia.
        sample(user, first, fa);
        for (u32 c = 0; c < chains.size(); ++c)
            for (u32 i = 0; i < runs[c].n; ++i) {
                const Vec2 w = apply_m(fa.m, fa.pins[chains[c].pins[i] % kMaxPins]);
                pts[base[c] + i] = Particle{w, w};
            }
        const i64 pre = static_cast<i64>(std::llround(kSwayPreRollSeconds * fps)) * sub;
        for (i64 k = -pre + 1; k <= 0; ++k) step_all(fa, static_cast<f64>(k) * h, pts);
        gSwaySteps += static_cast<u64>(pre);
        save(pts, entry->states);
        entry->sig.push_back(frame_sig(fa, chains));
        have = 0;
    } else if (have > target) {
        load(entry->states.data() + static_cast<usize>(target) * stride, pts);
        sample(user, frame, fa);
        have = target;
    } else {
        load(entry->states.data() + static_cast<usize>(have) * stride, pts);
        sample(user, first + have, fa);
    }
    // Quadro a quadro até o pedido, guardando cada fronteira.
    while (have < target) {
        sample(user, first + have + 1, fb);
        for (u32 s = 1; s <= sub; ++s) {
            lerp_frame(fa, fb, static_cast<f32>(s) / static_cast<f32>(sub), mid);
            step_all(mid, static_cast<f64>(have * sub + s) * h, pts);
        }
        gSwaySteps += sub;
        ++have;
        fa = fb;
        save(pts, entry->states);
        entry->sig.push_back(frame_sig(fa, chains));
    }
    // Entre dois quadros (motion blur): os passos que faltam, sem guardar.
    SwayFrame now = fa;
    if (rem > 0) {
        sample(user, frame + 1, fb);
        for (u32 s = 1; s <= rem; ++s) {
            lerp_frame(fa, fb, static_cast<f32>(s) / static_cast<f32>(sub), mid);
            step_all(mid, static_cast<f64>(target * sub + s) * h, pts);
        }
        now = mid;
    }
    // Deslocamento de cada pino, de volta para px da camada. Na cadeia filha a
    // raiz é o pino do pai (já contado lá); a força da filha vale só no que
    // ela balança por conta própria, o que herdou vem com a força do pai.
    for (u32 c = 0; c < chains.size(); ++c) {
        const ChainRun& r = runs[c];
        Vec2 inherited{};
        if (r.parent >= 0) {
            const u32 o = static_cast<u32>(r.parent), i = r.parentIndex;
            const Vec2 pw = apply_m(now.m, now.pins[chains[o].pins[i] % kMaxPins]);
            inherited = pts[base[o] + i].x - pw;
        }
        for (u32 i = (r.lockRoot || r.parent >= 0 ? 1u : 0u); i < r.n; ++i) {
            const u32 pin = chains[c].pins[i] % kMaxPins;
            const Vec2 w = apply_m(now.m, now.pins[pin]) + inherited;
            Vec2 d = unapply_lin(now.m, pts[base[c] + i].x - w) * r.strength;
            if (r.parent >= 0) d += unapply_lin(now.m, inherited) * runs[static_cast<u32>(r.parent)].strength;
            if (std::isfinite(d.x) && std::isfinite(d.y)) out[pin] += d;
        }
    }
}

// --- Avaliação do rig (render e palco) -----------------------------------------

f32 param_at(const Layer& l, const EffectInstance& e, u32 param, u32 component, f64 local) noexcept {
    if (param >= e.params.size() || component > 3) return 0.0f;
    const f32 base = e.params[param].constant.v[component];
    const Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(param, component));
    const f32 v = t ? t->value_or_f(local, base) : base;
    return std::isfinite(v) ? v : base;
}

bool pin_enabled(const EffectInstance& e, u32 i) noexcept {
    const u32 p = pin_on(i);
    return i < kMaxPins && pin_pos(i) < e.params.size() && e.params[p].constant.v[0] > 0.5f;
}

void rig_values_at(const Layer& l, const EffectInstance& e, f64 local, f32 out[kMaxRigParams]) noexcept {
    for (u32 p = 0; p < kMaxRigParams; ++p) {
        out[p] = 0.0f;
        if (p >= e.puppetRig.size() || e.puppetRig[p].name.empty() || rig_range(p) >= e.params.size()) continue;
        out[p] = std::clamp(param_at(l, e, rig_value(p), 0, local), -1.0f, 1.0f);
    }
}

void chains_of(const EffectInstance& e, std::vector<SwayChain>& out, std::vector<u32>* slots) {
    out.clear();
    if (slots) slots->clear();
    for (u32 c = 0; c < kMaxChains; ++c) {
        if (chain_param(c, kChainFields - 1) >= e.params.size()) break;
        auto k = [&](u32 f) { return e.params[chain_param(c, f)].constant.v[0]; };
        if (!(k(kChainOn) > 0.5f)) continue;
        const f32 cf = k(kChainCount);
        const u32 count = std::isfinite(cf) ? static_cast<u32>(std::clamp(std::lround(cf), 0l, static_cast<long>(kMaxChainPins))) : 0u;
        if (count < 2) continue;
        SwayChain ch;
        u32 pins[kMaxChainPins]{};
        unpack_chain_pins(k(kChainPinsA), k(kChainPinsB), count, pins);
        for (u32 i = 0; i < count; ++i) {
            if (!pin_enabled(e, pins[i])) continue;
            bool dup = false;
            for (u32 j = 0; j < ch.count; ++j) dup |= ch.pins[j] == pins[i];
            if (!dup) ch.pins[ch.count++] = pins[i];
        }
        if (ch.count < 2) continue;
        ch.p.stiffness = k(kChainStiffness);
        ch.p.damping = k(kChainDamping);
        ch.p.gravity = k(kChainGravity);
        ch.p.wind = k(kChainWind);
        ch.p.speed = k(kChainSpeed);
        ch.p.strength = k(kChainStrength);
        ch.p.wave = k(kChainWave);
        ch.p.tipWeight = k(kChainTipWeight);
        ch.p.randomness = k(kChainRandomness);
        const f32 seed = k(kChainSeed);
        ch.p.seed = std::isfinite(seed) ? static_cast<u32>(std::clamp(std::lround(seed), 0l, 9999l)) : 1u;
        ch.p.autoSway = k(kChainAuto) > 0.5f;
        ch.p.lockRoot = k(kChainLockRoot) > 0.5f;
        out.push_back(ch);
        if (slots) slots->push_back(c);
    }
}

u64 rig_input_hash(const Layer& l, const EffectInstance& e, f32 w, f32 h, f64 fps) noexcept {
    u64 x = 1469598103934665603ull ^ 0x5357415955ull;
    x = mix64(x, e.id);
    x = mixf(x, w);
    x = mixf(x, h);
    x = mixf(x, static_cast<f32>(fps));
    for (const ParamSlot& s : e.params)
        for (f32 v : s.constant.v) x = mixf(x, v);
    for (const PuppetRigParam& r : e.puppetRig) {
        x = mix64(x, r.name.size());
        for (const auto* keys : {&r.low, &r.high}) {
            x = mix64(x, keys->size());
            for (const PuppetPoseKey& k : *keys) { x = mix64(x, k.pin); x = mixf(x, k.delta.x); x = mixf(x, k.delta.y); x = mixf(x, k.angle); }
        }
    }
    x = mix64(x, static_cast<u64>(l.start.value));
    x = mix64(x, static_cast<u64>(l.end.value));
    x = mix64(x, static_cast<u64>(l.offset.value));
    x = mix64(x, l.parent.pack());
    for (const Vec3* v : {&l.transform.position, &l.transform.scale, &l.transform.rotation, &l.transform.anchor}) {
        x = mixf(x, v->x); x = mixf(x, v->y); x = mixf(x, v->z);
    }
    x = mixf(x, l.transform.skewX);
    x = mixf(x, l.transform.skewY);
    for (u32 i = 0; i < l.tracks.size(); ++i) {
        const Track& t = l.tracks.at(i);
        x = mix64(x, static_cast<u64>(t.property));
        x = mix64(x, t.effectIndex);
        x = mix64(x, t.effectParamIndex);
        x = mixf(x, t.staticValue);
        x = mix64(x, reinterpret_cast<uintptr_t>(t.has_expression() ? t.expression.get() : nullptr));
        x = mix64(x, t.keys.size());
        for (const Keyframe& k : t.keys) {
            x = mix64(x, static_cast<u64>(k.time.value));
            x = mixf(x, k.value);
            x = mix64(x, static_cast<u64>(k.interp));
            x = mixf(x, k.bx1); x = mixf(x, k.by1); x = mixf(x, k.bx2); x = mixf(x, k.by2);
            x = mixf(x, k.tangentIn); x = mixf(x, k.tangentOut);
        }
    }
    return x;
}

namespace {

struct SwaySampleCtx {
    const RigInput* in = nullptr;
    u64 onMask = 0;
};

/// Alvos dos pinos (sem balanço) e o mundo da camada no quadro local `frame`.
void sample_rig_frame(void* user, i64 frame, SwayFrame& out) {
    const SwaySampleCtx& ctx = *static_cast<const SwaySampleCtx*>(user);
    const RigInput& in = *ctx.in;
    const Layer& l = *in.layer;
    const EffectInstance& e = *in.effect;
    const f64 local = static_cast<f64>(frame);
    f32 vals[kMaxRigParams];
    rig_values_at(l, e, local, vals);
    Vec2 delta[kMaxPins];
    f32 angle[kMaxPins];
    rig_offsets(e.puppetRig, vals, kMaxRigParams, delta, angle);
    for (u32 i = 0; i < kMaxPins; ++i) {
        if (!((ctx.onMask >> i) & 1u)) { out.pins[i] = Vec2{}; continue; }
        out.pins[i] = Vec2{(param_at(l, e, pin_pos(i), 0, local) + delta[i].x) * in.width,
                           (param_at(l, e, pin_pos(i), 1, local) + delta[i].y) * in.height};
    }
    out.m[0] = 1.0f; out.m[1] = 0.0f; out.m[2] = 0.0f; out.m[3] = 1.0f; out.m[4] = 0.0f; out.m[5] = 0.0f;
    if (in.world) {
        f32 m[6];
        if (in.world(in.user, local + in.compOffset, m)) {
            bool finite = true;
            for (f32 v : m) finite &= std::isfinite(v);
            if (finite) for (int k = 0; k < 6; ++k) out.m[k] = m[k];
        }
    }
}

} // namespace

void rig_pins(const RigInput& in, f64 local, bool sway, std::vector<Pin>& out, std::vector<u32>* index) {
    out.clear();
    if (index) index->clear();
    if (!in.layer || !in.effect || !std::isfinite(local)) return;
    const Layer& l = *in.layer;
    const EffectInstance& e = *in.effect;
    const f32 w = std::max(1.0f, in.width), h = std::max(1.0f, in.height);
    const f32 diag = std::sqrt(w * w + h * h);
    f32 vals[kMaxRigParams];
    rig_values_at(l, e, local, vals);
    Vec2 delta[kMaxPins];
    f32 angle[kMaxPins];
    rig_offsets(e.puppetRig, vals, kMaxRigParams, delta, angle);
    Vec2 swing[kMaxPins]{};
    if (sway) {
        std::vector<SwayChain> chains;
        chains_of(e, chains);
        if (!chains.empty()) {
            SwaySampleCtx ctx;
            ctx.in = &in;
            for (u32 i = 0; i < kMaxPins; ++i) if (pin_enabled(e, i)) ctx.onMask |= 1ull << i;
            const i64 first = l.local_time(l.start).value;
            sway_offsets(chains, &sample_rig_frame, &ctx, first, local, in.fps, rig_input_hash(l, e, w, h, in.fps), swing);
        }
    }
    for (u32 i = 0; i < kMaxPins; ++i) {
        if (!pin_enabled(e, i)) continue;
        Pin p;
        const ParamValue& r = e.params[pin_rest(i)].constant;
        p.rest = Vec2{r.v[0] * w, r.v[1] * h};
        p.pos = Vec2{(param_at(l, e, pin_pos(i), 0, local) + delta[i].x) * w + swing[i].x,
                     (param_at(l, e, pin_pos(i), 1, local) + delta[i].y) * h + swing[i].y};
        if (pin_shape(i) < e.params.size()) {
            const f32 tf = e.params[pin_type(i)].constant.v[0];
            p.type = std::isfinite(tf) ? static_cast<u32>(std::clamp(std::lround(tf), 0l, static_cast<long>(kPinTypeCount - 1))) : 0u;
            p.angle = (param_at(l, e, pin_angle(i), 0, local) + angle[i]) * kDeg2Rad;
            const ParamValue& sh = e.params[pin_shape(i)].constant;
            p.amount = p.type == kPinOverlap ? std::clamp(sh.v[0], -100.0f, 100.0f) / 100.0f
                                             : std::clamp(sh.v[0], 0.0f, 100.0f) / 100.0f;
            p.radius = std::clamp(sh.v[1], 0.0f, 2.0f) * diag;
            if (!std::isfinite(p.amount)) p.amount = 0.0f;
            if (!std::isfinite(p.radius)) p.radius = 0.0f;
            if (!std::isfinite(p.angle)) p.angle = 0.0f;
        }
        out.push_back(p);
        if (index) index->push_back(i);
    }
}

} // namespace aurea::puppet
