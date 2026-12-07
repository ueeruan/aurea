// =============================================================================
//  Aurea / core / Math.hpp
//
//  Matemática do motor. Escrito à mão de propósito:
//
//   - o motor roda no caminho quente do preview (60 fps com dezenas de layers),
//     e a avaliação de transform + interpolação de curva acontece por frame,
//     por layer. Chamar uma biblioteca genérica aqui custa chamadas que o
//     compilador não consegue inline.
//
//   - nada aqui aloca, nada lança, tudo é constexpr onde faz sentido.
//
//  Convenção de matrizes: coluna-maior (column-major), igual a GLSL/MSL/Vulkan.
//  `m[col][row]` — matrizes são `Mat4::col[c]` = Vec4.
// =============================================================================
#pragma once

#include "aurea/core/Types.hpp"

#include <cmath>
#include <algorithm>

namespace aurea {

inline constexpr f32 kPi      = 3.14159265358979323846f;
inline constexpr f32 kTwoPi   = 6.28318530717958647692f;
inline constexpr f32 kHalfPi  = 1.57079632679489661923f;
inline constexpr f32 kDeg2Rad = kPi / 180.0f;
inline constexpr f32 kRad2Deg = 180.0f / kPi;
inline constexpr f32 kEpsilon = 1e-6f;

[[nodiscard]] constexpr f32 clampf(f32 v, f32 lo, f32 hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}
[[nodiscard]] constexpr f32 saturate(f32 v) noexcept { return clampf(v, 0.0f, 1.0f); }
[[nodiscard]] constexpr f32 lerpf(f32 a, f32 b, f32 t) noexcept { return a + (b - a) * t; }
[[nodiscard]] constexpr i32 clampi(i32 v, i32 lo, i32 hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

/// Aproximação de `pow` para expoentes pequenos — usada na atenuação de luz e
/// no falloff de partículas, onde a precisão total é irrelevante.
[[nodiscard]] inline f32 fast_pow(f32 base, f32 exp) noexcept { return std::pow(base, exp); }

// -----------------------------------------------------------------------------
// Vec2
// -----------------------------------------------------------------------------
struct Vec2 {
    f32 x = 0.0f, y = 0.0f;

    constexpr Vec2() = default;
    constexpr Vec2(f32 x_, f32 y_) noexcept : x(x_), y(y_) {}
    constexpr explicit Vec2(f32 s) noexcept : x(s), y(s) {}

    friend constexpr Vec2 operator+(Vec2 a, Vec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2 operator-(Vec2 a, Vec2 b) noexcept { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Vec2 operator*(Vec2 a, f32 s) noexcept { return {a.x * s, a.y * s}; }
    friend constexpr Vec2 operator/(Vec2 a, f32 s) noexcept { return {a.x / s, a.y / s}; }
    friend constexpr Vec2 operator-(Vec2 a) noexcept { return {-a.x, -a.y}; }
    constexpr Vec2& operator+=(Vec2 o) noexcept { x += o.x; y += o.y; return *this; }
    constexpr Vec2& operator-=(Vec2 o) noexcept { x -= o.x; y -= o.y; return *this; }
    friend constexpr bool operator==(Vec2, Vec2) noexcept = default;

    [[nodiscard]] constexpr f32 dot(Vec2 o) const noexcept { return x * o.x + y * o.y; }
    [[nodiscard]] constexpr f32 length_sq() const noexcept { return dot(*this); }
    [[nodiscard]] inline f32 length() const noexcept { return std::sqrt(length_sq()); }
    [[nodiscard]] inline Vec2 normalized() const noexcept {
        const f32 l = length();
        return l > kEpsilon ? Vec2{x / l, y / l} : Vec2{0.0f, 0.0f};
    }
};

// -----------------------------------------------------------------------------
// Vec3
// -----------------------------------------------------------------------------
struct Vec3 {
    f32 x = 0.0f, y = 0.0f, z = 0.0f;

    constexpr Vec3() = default;
    constexpr Vec3(f32 x_, f32 y_, f32 z_) noexcept : x(x_), y(y_), z(z_) {}
    constexpr explicit Vec3(f32 s) noexcept : x(s), y(s), z(s) {}

    friend constexpr Vec3 operator+(Vec3 a, Vec3 b) noexcept { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
    friend constexpr Vec3 operator-(Vec3 a, Vec3 b) noexcept { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
    friend constexpr Vec3 operator*(Vec3 a, f32 s) noexcept { return {a.x*s, a.y*s, a.z*s}; }
    friend constexpr Vec3 operator*(f32 s, Vec3 a) noexcept { return a * s; }
    friend constexpr Vec3 operator/(Vec3 a, f32 s) noexcept { return {a.x/s, a.y/s, a.z/s}; }
    friend constexpr Vec3 operator-(Vec3 a) noexcept { return {-a.x, -a.y, -a.z}; }
    constexpr Vec3& operator+=(Vec3 o) noexcept { x+=o.x; y+=o.y; z+=o.z; return *this; }
    friend constexpr bool operator==(Vec3, Vec3) noexcept = default;

    [[nodiscard]] constexpr f32 dot(Vec3 o) const noexcept { return x*o.x + y*o.y + z*o.z; }
    [[nodiscard]] constexpr Vec3 cross(Vec3 o) const noexcept {
        return {y*o.z - z*o.y, z*o.x - x*o.z, x*o.y - y*o.x};
    }
    [[nodiscard]] constexpr f32 length_sq() const noexcept { return dot(*this); }
    [[nodiscard]] inline f32 length() const noexcept { return std::sqrt(length_sq()); }
    [[nodiscard]] inline Vec3 normalized() const noexcept {
        const f32 l = length();
        return l > kEpsilon ? Vec3{x/l, y/l, z/l} : Vec3{0.0f, 0.0f, 0.0f};
    }
    [[nodiscard]] static constexpr Vec3 lerp(Vec3 a, Vec3 b, f32 t) noexcept {
        return {lerpf(a.x,b.x,t), lerpf(a.y,b.y,t), lerpf(a.z,b.z,t)};
    }
};

// -----------------------------------------------------------------------------
// Vec4 — também usado como cor linear (RGBA, pré-multiplicado onde couber)
// -----------------------------------------------------------------------------
struct Vec4 {
    f32 x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;

    constexpr Vec4() = default;
    constexpr Vec4(f32 x_, f32 y_, f32 z_, f32 w_) noexcept : x(x_), y(y_), z(z_), w(w_) {}
    constexpr Vec4(Vec3 v, f32 w_) noexcept : x(v.x), y(v.y), z(v.z), w(w_) {}
    constexpr explicit Vec4(f32 s) noexcept : x(s), y(s), z(s), w(s) {}

    friend constexpr Vec4 operator+(Vec4 a, Vec4 b) noexcept { return {a.x+b.x,a.y+b.y,a.z+b.z,a.w+b.w}; }
    friend constexpr Vec4 operator-(Vec4 a, Vec4 b) noexcept { return {a.x-b.x,a.y-b.y,a.z-b.z,a.w-b.w}; }
    friend constexpr Vec4 operator*(Vec4 a, f32 s) noexcept { return {a.x*s,a.y*s,a.z*s,a.w*s}; }
    friend constexpr Vec4 operator*(f32 s, Vec4 a) noexcept { return a * s; }
    /// Produto componente a componente — é o blend multiplicativo do compositor.
    friend constexpr Vec4 operator*(Vec4 a, Vec4 b) noexcept {
        return {a.x*b.x, a.y*b.y, a.z*b.z, a.w*b.w};
    }
    friend constexpr bool operator==(Vec4, Vec4) noexcept = default;

    [[nodiscard]] constexpr f32 dot(Vec4 o) const noexcept { return x*o.x + y*o.y + z*o.z + w*o.w; }
    [[nodiscard]] constexpr Vec3 xyz() const noexcept { return {x, y, z}; }
    [[nodiscard]] static constexpr Vec4 lerp(Vec4 a, Vec4 b, f32 t) noexcept {
        return {lerpf(a.x,b.x,t), lerpf(a.y,b.y,t), lerpf(a.z,b.z,t), lerpf(a.w,b.w,t)};
    }
};

// -----------------------------------------------------------------------------
// Rect
// -----------------------------------------------------------------------------
struct Rect {
    f32 x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;

    constexpr Rect() = default;
    constexpr Rect(f32 x_, f32 y_, f32 w_, f32 h_) noexcept : x(x_), y(y_), w(w_), h(h_) {}

    [[nodiscard]] constexpr f32 right()  const noexcept { return x + w; }
    [[nodiscard]] constexpr f32 bottom() const noexcept { return y + h; }
    [[nodiscard]] constexpr f32 area()   const noexcept { return w * h; }
    [[nodiscard]] constexpr bool empty() const noexcept { return w <= 0.0f || h <= 0.0f; }

    [[nodiscard]] constexpr bool contains(Vec2 p) const noexcept {
        return p.x >= x && p.x < right() && p.y >= y && p.y < bottom();
    }
    [[nodiscard]] constexpr bool intersects(Rect o) const noexcept {
        return !(o.x >= right() || o.right() <= x || o.y >= bottom() || o.bottom() <= y);
    }
    [[nodiscard]] static constexpr Rect intersect(Rect a, Rect b) noexcept {
        const f32 nx = std::max(a.x, b.x);
        const f32 ny = std::max(a.y, b.y);
        const f32 nr = std::min(a.right(),  b.right());
        const f32 nb = std::min(a.bottom(), b.bottom());
        return Rect{nx, ny, std::max(0.0f, nr - nx), std::max(0.0f, nb - ny)};
    }
    [[nodiscard]] static constexpr Rect unite(Rect a, Rect b) noexcept {
        const f32 nx = std::min(a.x, b.x);
        const f32 ny = std::min(a.y, b.y);
        const f32 nr = std::max(a.right(),  b.right());
        const f32 nb = std::max(a.bottom(), b.bottom());
        return Rect{nx, ny, nr - nx, nb - ny};
    }
};

// -----------------------------------------------------------------------------
// Quaternion — rotação 3D. Guardado normalizado.
// -----------------------------------------------------------------------------
struct Quat {
    f32 x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;

    constexpr Quat() = default;
    constexpr Quat(f32 x_, f32 y_, f32 z_, f32 w_) noexcept : x(x_), y(y_), z(z_), w(w_) {}

    [[nodiscard]] static Quat identity() noexcept { return {0,0,0,1}; }

    [[nodiscard]] static Quat from_axis_angle(Vec3 axis, f32 radians) noexcept {
        const Vec3 a = axis.normalized();
        const f32 h = radians * 0.5f;
        const f32 s = std::sin(h);
        return {a.x*s, a.y*s, a.z*s, std::cos(h)};
    }

    /// Ordem ZYX (yaw → pitch → roll), que é a convenção de Euler usada na
    /// UI do editor: rotação em Z é o giro 2D do dia a dia, X e Y inclinam.
    [[nodiscard]] static Quat from_euler_zyx(f32 rx, f32 ry, f32 rz) noexcept {
        const f32 cx = std::cos(rx*0.5f), sx = std::sin(rx*0.5f);
        const f32 cy = std::cos(ry*0.5f), sy = std::sin(ry*0.5f);
        const f32 cz = std::cos(rz*0.5f), sz = std::sin(rz*0.5f);
        return {
            sx*cy*cz - cx*sy*sz,
            cx*sy*cz + sx*cy*sz,
            cx*cy*sz - sx*sy*cz,
            cx*cy*cz + sx*sy*sz,
        };
    }

    [[nodiscard]] Quat operator*(const Quat& o) const noexcept {
        return {
            w*o.x + x*o.w + y*o.z - z*o.y,
            w*o.y - x*o.z + y*o.w + z*o.x,
            w*o.z + x*o.y - y*o.x + z*o.w,
            w*o.w - x*o.x - y*o.y - z*o.z,
        };
    }

    [[nodiscard]] Quat normalized() const noexcept {
        const f32 l = std::sqrt(x*x + y*y + z*z + w*w);
        if (l < kEpsilon) return identity();
        return {x/l, y/l, z/l, w/l};
    }

    [[nodiscard]] static Quat slerp(Quat a, Quat b, f32 t) noexcept {
        f32 d = a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w;
        if (d < 0.0f) { b = {-b.x,-b.y,-b.z,-b.w}; d = -d; }
        if (d > 0.9995f) {
            return Quat{lerpf(a.x,b.x,t), lerpf(a.y,b.y,t), lerpf(a.z,b.z,t), lerpf(a.w,b.w,t)}.normalized();
        }
        const f32 theta = std::acos(clampf(d, -1.0f, 1.0f));
        const f32 st = std::sin(theta);
        const f32 wa = std::sin((1.0f - t) * theta) / st;
        const f32 wb = std::sin(t * theta) / st;
        return {a.x*wa + b.x*wb, a.y*wa + b.y*wb, a.z*wa + b.z*wb, a.w*wa + b.w*wb};
    }
};

// -----------------------------------------------------------------------------
// Mat4 — coluna-maior. `col[c]` é a coluna c.
// -----------------------------------------------------------------------------
struct Mat4 {
    Vec4 col[4] = {
        {1,0,0,0},
        {0,1,0,0},
        {0,0,1,0},
        {0,0,0,1},
    };

    [[nodiscard]] static constexpr Mat4 identity() noexcept { return Mat4{}; }

    [[nodiscard]] static Mat4 translation(Vec3 t) noexcept {
        Mat4 m;
        m.col[3] = {t.x, t.y, t.z, 1.0f};
        return m;
    }

    [[nodiscard]] static Mat4 scale(Vec3 s) noexcept {
        Mat4 m;
        m.col[0].x = s.x;
        m.col[1].y = s.y;
        m.col[2].z = s.z;
        return m;
    }

    [[nodiscard]] static Mat4 from_quat(Quat q) noexcept {
        const f32 xx = q.x*q.x, yy = q.y*q.y, zz = q.z*q.z;
        const f32 xy = q.x*q.y, xz = q.x*q.z, yz = q.y*q.z;
        const f32 wx = q.w*q.x, wy = q.w*q.y, wz = q.w*q.z;
        Mat4 m;
        m.col[0] = {1.0f - 2.0f*(yy+zz),        2.0f*(xy+wz),        2.0f*(xz-wy),        0.0f};
        m.col[1] = {       2.0f*(xy-wz), 1.0f - 2.0f*(xx+zz),        2.0f*(yz+wx),        0.0f};
        m.col[2] = {       2.0f*(xz+wy),        2.0f*(yz-wx), 1.0f - 2.0f*(xx+yy),        0.0f};
        m.col[3] = {0.0f, 0.0f, 0.0f, 1.0f};
        return m;
    }

    /// Matriz de perspectiva com profundidade reversa em [0,1] (Vulkan/Metal).
    /// `fovYRadians` é o campo de visão vertical.
    [[nodiscard]] static Mat4 perspective(f32 fovYRadians, f32 aspect,
                                          f32 nearZ, f32 farZ) noexcept {
        const f32 f = 1.0f / std::tan(fovYRadians * 0.5f);
        Mat4 m;
        m.col[0] = {f / aspect, 0.0f, 0.0f, 0.0f};
        m.col[1] = {0.0f, f, 0.0f, 0.0f};
        m.col[2] = {0.0f, 0.0f, farZ / (nearZ - farZ), -1.0f};
        m.col[3] = {0.0f, 0.0f, (nearZ * farZ) / (nearZ - farZ), 0.0f};
        return m;
    }

    /// Ortográfica em [0,1]. É o que o compositor 2D usa: as layers vivem em
    /// espaço de composição, sem perspectiva.
    [[nodiscard]] static Mat4 ortho(f32 left, f32 right_, f32 bottom, f32 top,
                                    f32 nearZ, f32 farZ) noexcept {
        Mat4 m;
        m.col[0] = {2.0f / (right_ - left), 0.0f, 0.0f, 0.0f};
        m.col[1] = {0.0f, 2.0f / (top - bottom), 0.0f, 0.0f};
        m.col[2] = {0.0f, 0.0f, 1.0f / (nearZ - farZ), 0.0f};
        m.col[3] = {-(right_ + left) / (right_ - left),
                    -(top + bottom) / (top - bottom),
                    nearZ / (nearZ - farZ), 1.0f};
        return m;
    }

    /// Olha de `eye` para `center`. Constrói a base como o Vulkan espera:
    /// Z apontando para trás do alvo (right-handed, profundidade cresce).
    [[nodiscard]] static Mat4 look_at(Vec3 eye, Vec3 center, Vec3 up) noexcept {
        const Vec3 f = (center - eye).normalized();
        Vec3 s = f.cross(up).normalized();
        if (s.length_sq() < kEpsilon) {
            // Câmera olhando exatamente na direção de `up`: escolhe um eixo
            // arbitrário em vez de produzir NaN.
            s = f.cross(Vec3{0.0f, 0.0f, 1.0f}).normalized();
        }
        const Vec3 u = s.cross(f);
        Mat4 m;
        m.col[0] = { s.x,  u.x, -f.x, 0.0f};
        m.col[1] = { s.y,  u.y, -f.y, 0.0f};
        m.col[2] = { s.z,  u.z, -f.z, 0.0f};
        m.col[3] = {-s.dot(eye), -u.dot(eye), f.dot(eye), 1.0f};
        return m;
    }

    [[nodiscard]] Mat4 operator*(const Mat4& o) const noexcept {
        Mat4 r;
        for (int c = 0; c < 4; ++c) {
            const Vec4& oc = o.col[c];
            r.col[c] = {
                col[0].x*oc.x + col[1].x*oc.y + col[2].x*oc.z + col[3].x*oc.w,
                col[0].y*oc.x + col[1].y*oc.y + col[2].y*oc.z + col[3].y*oc.w,
                col[0].z*oc.x + col[1].z*oc.y + col[2].z*oc.z + col[3].z*oc.w,
                col[0].w*oc.x + col[1].w*oc.y + col[2].w*oc.z + col[3].w*oc.w,
            };
        }
        return r;
    }

    [[nodiscard]] Vec4 operator*(Vec4 v) const noexcept {
        return {
            col[0].x*v.x + col[1].x*v.y + col[2].x*v.z + col[3].x*v.w,
            col[0].y*v.x + col[1].y*v.y + col[2].y*v.z + col[3].y*v.w,
            col[0].z*v.x + col[1].z*v.y + col[2].z*v.z + col[3].z*v.w,
            col[0].w*v.x + col[1].w*v.y + col[2].w*v.z + col[3].w*v.w,
        };
    }

    [[nodiscard]] Vec3 transform_point(Vec3 p) const noexcept {
        const Vec4 r = (*this) * Vec4{p, 1.0f};
        if (std::abs(r.w) < kEpsilon) return r.xyz();
        return Vec3{r.x / r.w, r.y / r.w, r.z / r.w};
    }
};

// -----------------------------------------------------------------------------
// Color — linear, com conversões explícitas. Nada converte sozinho: o pipeline
// de cor é declarado em ColorPipeline, não implícito aqui.
// -----------------------------------------------------------------------------
struct Color {
    f32 r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;

    constexpr Color() = default;
    constexpr Color(f32 r_, f32 g_, f32 b_, f32 a_ = 1.0f) noexcept : r(r_), g(g_), b(b_), a(a_) {}

    [[nodiscard]] static constexpr Color from_hex(u32 rgba) noexcept {
        return Color{static_cast<f32>((rgba >> 24) & 0xFF) / 255.0f,
                     static_cast<f32>((rgba >> 16) & 0xFF) / 255.0f,
                     static_cast<f32>((rgba >>  8) & 0xFF) / 255.0f,
                     static_cast<f32>( rgba        & 0xFF) / 255.0f};
    }

    [[nodiscard]] constexpr Vec4 to_vec4() const noexcept { return {r, g, b, a}; }

    /// sRGB codificado → linear. Usado na entrada de textura e no brush.
    [[nodiscard]] static inline f32 srgb_to_linear(f32 c) noexcept {
        return c <= 0.04045f ? c / 12.92f
                             : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    /// linear → sRGB codificado. Usado só na saída para display.
    [[nodiscard]] static inline f32 linear_to_srgb(f32 c) noexcept {
        return c <= 0.0031308f ? c * 12.92f
                               : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    }
};

// -----------------------------------------------------------------------------
// Interpolação de curva — núcleo do avaliador de keyframes.
// -----------------------------------------------------------------------------

/// Bezier cúbico na forma de cubic-bezier(x1,y1,x2,y2) da UI.
/// Newton limitado ao intervalo da raiz, com bisseção quando a tangente é
/// horizontal ou o passo sair do intervalo. A convergência é medida no
/// parâmetro, não só em x: uma tangente horizontal pode ter erro mínimo em x
/// e ainda estar longe do valor animado correto.
[[nodiscard]] inline f32 cubic_bezier(f32 x1, f32 y1, f32 x2, f32 y2, f32 x) noexcept {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;

    auto sample = [](f64 t, f64 a1, f64 a2) noexcept {
        const f64 mt = 1.0 - t;
        return 3.0*mt*mt*t*a1 + 3.0*mt*t*t*a2 + t*t*t;
    };
    auto slope = [](f64 t, f64 a1, f64 a2) noexcept {
        const f64 mt = 1.0 - t;
        return 3.0*mt*mt*a1 + 6.0*mt*t*(a2 - a1) + 3.0*t*t*(1.0 - a2);
    };

    f64 lo = 0.0, hi = 1.0, t = x;
    for (int i = 0; i < 28; ++i) {
        const f64 err = sample(t, x1, x2) - static_cast<f64>(x);
        if (err == 0.0) break;
        if (err < 0.0) lo = t; else hi = t;
        const f64 d = slope(t, x1, x2);
        f64 next = (lo + hi) * 0.5;
        if (std::abs(d) > 1e-12) {
            const f64 newton = t - err / d;
            if (newton > lo && newton < hi) next = newton;
        }
        if (std::abs(next - t) < 1e-9) {
            t = next;
            break;
        }
        t = next;
    }
    return static_cast<f32>(sample(t, y1, y2));
}

// -----------------------------------------------------------------------------
// Curvas com parâmetros (Quique, Elástico, Overshoot).
//
// Os parâmetros moram nos quatro floats da bézier, que essas curvas não usam:
// `by2 == kEaseParamMarker` liga a leitura de bx1 (parâmetro A, 0..1), by1
// (parâmetro B, 0..1) e bx2 (sentido: < 0,5 = invertida, "entrada"). O marcador
// fica fora da faixa editável da bézier (−2..3): um projeto gravado antes nunca
// tem −10 ali e avalia exatamente como antes. O formato do arquivo não muda.
// -----------------------------------------------------------------------------
inline constexpr f32 kEaseParamMarker = -10.0f;

/// Quantidade CONTÍNUA de oscilações/saltos: a alça do gráfico desliza sem
/// pular de um em um. Perto de um inteiro (ruído de float de projetos e sliders)
/// vale o inteiro, e aí a curva é exatamente a de sempre.
[[nodiscard]] inline f32 ease_count(f32 v, f32 lo, f32 hi) noexcept {
    if (!(v > lo)) return lo;
    if (v >= hi) return hi;
    const f32 r = std::round(v);
    return std::fabs(v - r) < 0.002f ? r : v;
}

/// Overshoot: A = quanto passa do fim (0..1 → s 0..5). O padrão é o clássico
/// s = 1,70158 (≈ 10 % além do valor final).
inline constexpr f32 kOvershootMaxStrength = 5.0f;
inline constexpr f32 kOvershootDefaultAmount = 1.70158f / kOvershootMaxStrength;
/// Elástico: A = oscilações (A·8 ciclos, 1..8, com fração), B = amortecimento
/// (k = 2 + 16·B). O padrão (3 ciclos, k 6) é a curva elástica de sempre.
inline constexpr f32 kElasticDefaultCycles = 3.0f / 8.0f;
inline constexpr f32 kElasticDefaultDamping = 0.25f;

/// Degraus (A = quantidade, 2..32), Repetir (A = vezes, 1..16, B = suavização
/// na entrada, x2 = suavização na saída), Vai e volta (A = meias-voltas
/// 2·round(8A)+1), Onda (A = ciclos 1..16, B = amplitude 0..0,5) e Aleatório
/// (A = degraus 2..32, B = suavização, x2 = semente). Todas começam em 0 e
/// TERMINAM em 1: o keyframe seguinte é exato.
inline constexpr f32 kStepsDefaultCount = 2.0f / 30.0f;      ///< 4 degraus (o de sempre)
inline constexpr f32 kRepeatDefaultCount = 2.0f / 15.0f;     ///< 3 vezes
inline constexpr f32 kPingPongDefaultCount = 1.0f / 8.0f;    ///< 3 meias-voltas
inline constexpr f32 kWaveDefaultCycles = 2.0f / 15.0f;      ///< 3 ciclos
inline constexpr f32 kWaveDefaultAmplitude = 0.3f;           ///< 0,15 do trecho
inline constexpr f32 kRandomDefaultCount = 6.0f / 30.0f;     ///< 8 degraus
inline constexpr f32 kRandomDefaultSmooth = 0.0f;
inline constexpr f32 kCyclicDefaultCount = 3.0f / 8.0f;

/// 1.1.5: Cíclica com quatro ajustes. bx1 = c/8, com fração: cada ciclo dura
/// 1/(c + ½) do trecho; by1 = onde fica o pico dentro do ciclo; bx2 guarda dois
/// valores de 0 a 1: decaimento (a base sobe até ele) e pontas (0 onda, 1 reta).
/// by1 = 0 é a Cíclica de sempre, com a mesma conta: projeto antigo não muda.
inline constexpr f32 kCyclicPackScale = 1002001.0f;
[[nodiscard]] inline f32 cyclic_pack(f32 decay, f32 sharp) noexcept {
    return (std::round(clampf(decay, 0.0f, 1.0f) * 1000.0f) * 1001.0f + std::round(clampf(sharp, 0.0f, 1.0f) * 1000.0f)) / kCyclicPackScale;
}
[[nodiscard]] inline f32 cyclic_shape_ease(f32 t, f32 a, f32 peak, f32 packed) noexcept {
    const f32 period = 1.0f / (clampf(a, 0.0f, 1.0f) * 8.0f + 0.5f);
    const f32 top = clampf(peak, 0.02f, 0.98f);
    const int bits = std::clamp(static_cast<int>(std::round(clampf(packed, 0.0f, 1.0f) * kCyclicPackScale)), 0, 1002000);
    const f32 decay = static_cast<f32>(bits / 1001) / 1000.0f, sharp = static_cast<f32>(bits % 1001) / 1000.0f;
    const f32 p = t / period, f = p - std::floor(p);
    const f32 u = f < top ? f / top : 1.0f - (f - top) / (1.0f - top);
    const f32 wave = 0.5f - 0.5f * std::cos(kPi * u);
    const f32 base = decay * t;
    return base + (1.0f - base) * (wave + (u - wave) * sharp);
}

/// 1.1.5: Quique em loop (`Interpolation::BounceLoop`) e Quique decrescente
/// (`BounceDecay`). Usuário: "the ones we have feel stiff and only last for a
/// certain amount of time. I want a looping bounce graph". O Quique de sempre
/// encolhe os saltos no tempo (acaba cedo); aqui TODOS os saltos têm a mesma
/// duração e ocupam o trecho inteiro: a queda inicial (meio arco, de 0 a 1) e
/// depois N arcos balísticos que tocam o valor final (1) no fim de cada um.
///   A (bx1) = saltos, 1 + A·15 → 1..16, com fração: o último salto nasce aos poucos (mais que
///             16 não cabe nos 64 pontos da curva livre ao converter)
///   B (by1) = altura do salto (0..1 do trecho; 1 = volta ao valor inicial)
///   C (bx2) = decaimento (só no BounceDecay): cada salto tem (1 − 0,9·C) da
///             altura do anterior.
/// Termina EXATAMENTE em 1 (o keyframe seguinte é exato), começa em 0.
inline constexpr u32 kBounceLoopMaxCount = 16;
inline constexpr f32 kBounceLoopDefaultCount = 5.0f / 15.0f;     ///< 6 saltos
inline constexpr f32 kBounceLoopDefaultHeight = 1.0f;
inline constexpr f32 kBounceDecayDefaultDecay = 0.35f;            ///< ≈ 0,69 da altura a cada salto

/// Saltos (1..16) guardados em A.
[[nodiscard]] inline u32 bounce_loop_count(f32 a) noexcept {
    return 1u + static_cast<u32>(std::clamp(static_cast<int>(std::round(clampf(a, 0.0f, 1.0f) * 15.0f)), 0, 15));
}

/// O A de `count` saltos (1..16).
[[nodiscard]] inline f32 bounce_loop_pack_count(u32 count) noexcept {
    return static_cast<f32>(std::clamp<u32>(count, 1u, kBounceLoopMaxCount) - 1u) / 15.0f;
}

/// O quique que dura o trecho inteiro. `decay01` = 0 dá saltos iguais (o loop).
[[nodiscard]] inline f32 bounce_loop_ease(f32 t, f32 count01, f32 height01, f32 decay01) noexcept {
    if (!(t > 0.0f)) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const f32 n = 1.0f + ease_count(count01 * 15.0f, 0.0f, 15.0f);
    const u32 arcs = static_cast<u32>(std::ceil(n));
    const f32 last = n - static_cast<f32>(arcs - 1u);   // duração do último arco (1 = inteiro)
    const f32 height = clampf(height01, 0.0f, 1.0f);
    const f32 ratio = 1.0f - 0.9f * clampf(decay01, 0.0f, 1.0f);
    // Meio arco de queda + n arcos inteiros, todos com a mesma duração.
    const f32 p = t * (n + 0.5f);
    if (p < 0.5f) return 4.0f * p * p;
    const f32 q = p - 0.5f;
    const u32 k = std::min(static_cast<u32>(q), arcs - 1u);
    // Mesma gravidade: o arco mais curto sobe com o quadrado da duração.
    const f32 span = k + 1u == arcs ? last : 1.0f;
    const f32 u = clampf((q - static_cast<f32>(k)) / span, 0.0f, 1.0f);
    const f32 h = height * span * span * std::pow(ratio, static_cast<f32>(k));
    return 1.0f - 4.0f * h * u * (1.0f - u);
}

/// Repetir com RETORNO SUAVE (testadora, dez/2026: "make this ease too, so
/// it's not a drastic repeat transition"). Entre um ciclo e o seguinte a curva
/// volta de 1 a 0 numa curva em S que continua a velocidade dos dois lados
/// (Hermite: sem degrau e sem quina), em vez de cair na vertical.
///
/// O parâmetro mora na FRAÇÃO de A, abaixo do inteiro das vezes:
///   A = (vezes − 1 − 0,4·retorno) / 15, retorno em 0..1.
/// round(A·15) continua dando as mesmas vezes em qualquer leitor (o motor e as
/// UIs antigas arredondam e ignoram a fração), então um projeto gravado antes
/// (retorno 0: A exato) avalia byte a byte igual, e um app antigo abrindo um
/// projeto novo vê o dente de serra de sempre. Com 1 vez não há costura, e A
/// fica em 0 (a fração cairia abaixo de zero).
inline constexpr f32 kRepeatReturnPack = 0.4f;
/// Fração do ciclo que o retorno ocupa quando o retorno vale 1 (metade: a volta
/// demora o mesmo que a subida).
inline constexpr f32 kRepeatReturnMaxShare = 0.5f;

/// Retorno suave (0..1) guardado em A. 0 = o dente de serra de sempre. Um
/// resto menor que 0,002 é ruído de float de (vezes − 1)/15 e vale 0; um resto
/// maior que 0,4 (A fora da grade, escrito à mão pelo MCP antes do retorno)
/// também vale 0 — esses projetos continuam no dente de serra.
[[nodiscard]] inline f32 repeat_return_of(f32 a) noexcept {
    const f32 v = saturate(a) * 15.0f;
    const f32 gap = std::round(v) - v;
    if (gap < 0.002f || gap > kRepeatReturnPack + 0.002f) return 0.0f;
    return clampf(gap / kRepeatReturnPack, 0.0f, 1.0f);
}

/// O A do Repetir com `count` vezes (1..16) e retorno 0..1.
[[nodiscard]] inline f32 repeat_pack_count(u32 count, f32 ret) noexcept {
    const u32 n = std::clamp<u32>(count, 1u, 16u);
    const f32 r = n > 1 ? clampf(ret, 0.0f, 1.0f) : 0.0f;
    return (static_cast<f32>(n - 1) - kRepeatReturnPack * r) / 15.0f;
}

/// Uma subida do Repetir (0→1): Hermite com as velocidades de ponta
/// 1−easeIn e 1−easeOut (em [0,1], o que mantém a subida monotônica).
[[nodiscard]] inline f32 repeat_rise(f32 u, f32 easeIn, f32 easeOut) noexcept {
    const f32 remaining = 1.0f - u;
    return u + u * remaining * (easeOut * u - easeIn * remaining);
}

/// Curvas que guardam parâmetros nos quatro floats (com o marcador em by2).
[[nodiscard]] constexpr bool ease_has_params(Interpolation kind) noexcept {
    return kind == Interpolation::Bounce || kind == Interpolation::Elastic || kind == Interpolation::Overshoot
        || kind == Interpolation::Steps || kind == Interpolation::Repeat || kind == Interpolation::PingPong
        || kind == Interpolation::Wave || kind == Interpolation::Random || kind == Interpolation::Cyclic
        || kind == Interpolation::BounceLoop || kind == Interpolation::BounceDecay;
}
/// Só estas têm espelho exato pelos parâmetros (x2 = sentido).
[[nodiscard]] constexpr bool ease_has_mirror_param(Interpolation kind) noexcept {
    return kind == Interpolation::Bounce || kind == Interpolation::Elastic || kind == Interpolation::Overshoot;
}

/// Hash inteiro → [0,1) (degraus aleatórios determinísticos: export = prévia).
[[nodiscard]] inline f32 ease_hash01(u32 i, u32 seed) noexcept {
    u32 h = i * 0x9E3779B1u ^ (seed + 0x7F4A7C15u);
    h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    return static_cast<f32>(h >> 8) * (1.0f / 16777216.0f);
}

[[nodiscard]] inline f32 ease_cycle_curve(Interpolation kind, f32 t, f32 a, f32 b, f32 c) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    switch (kind) {
        case Interpolation::Steps: {
            const f32 n = static_cast<f32>(2 + std::clamp(static_cast<int>(std::round(a * 30.0f)), 0, 30));
            return std::floor(t * n) / n;
        }
        case Interpolation::Repeat: {
            const f32 n = 1.0f + std::round(saturate(a) * 15.0f);
            const f32 easeIn = saturate(b);
            const f32 easeOut = saturate(c);
            const f32 ret = n > 1.0f ? repeat_return_of(a) : 0.0f;
            if (ret <= 0.0f) {
                // O dente de serra de sempre (projetos gravados antes do retorno).
                const f32 p = t * n;
                const f32 u = p - std::floor(p);
                if (easeIn == 0.0f && easeOut == 0.0f) return u;
                // Hermite de 0 a 1, com as velocidades de ponta 1-easeIn e 1-easeOut.
                // As duas estão em [0,1], o que mantém cada ciclo monotônico.
                return repeat_rise(u, easeIn, easeOut);
            }
            // Retorno suave: cada ciclo = subida (1−ρ) + volta (ρ); o último só
            // sobe (termina em 1, o keyframe seguinte é exato). Todas as subidas
            // têm a mesma duração: o trecho tem n − ρ ciclos de comprimento.
            const f32 rho = kRepeatReturnMaxShare * ret;
            const f32 rise = 1.0f - rho;
            const f32 p = t * (n - rho);
            const f32 k = std::floor(p);
            if (k >= n - 1.0f) return repeat_rise(clampf((p - (n - 1.0f)) / rise, 0.0f, 1.0f), easeIn, easeOut);
            const f32 f = p - k;
            if (f < rise) return repeat_rise(f / rise, easeIn, easeOut);
            // A volta de 1 a 0: Hermite com as velocidades que a subida tem nas
            // pontas (no tempo da volta), então a costura é contínua na posição e
            // na velocidade. Subida com ease (velocidade 0) → S puro.
            const f32 s = clampf((f - rise) / rho, 0.0f, 1.0f);
            const f32 m0 = (1.0f - easeOut) * rho / rise;
            const f32 m1 = (1.0f - easeIn) * rho / rise;
            const f32 s2 = s * s, s3 = s2 * s;
            return (2.0f * s3 - 3.0f * s2 + 1.0f) + (s3 - 2.0f * s2 + s) * m0 + (s3 - s2) * m1;
        }
        case Interpolation::PingPong: {
            const int h = 2 * std::clamp(static_cast<int>(std::round(a * 8.0f)), 0, 8) + 1;
            const f32 p = t * static_cast<f32>(h);
            const int k = static_cast<int>(std::floor(p));
            const f32 f = p - static_cast<f32>(k);
            return (k % 2 == 0) ? f : 1.0f - f;
        }
        case Interpolation::Wave: {
            const f32 n = 1.0f + ease_count(a * 15.0f, 0.0f, 15.0f);
            // Com fração de ciclo, a reta tira a sobra do fim (a curva pousa em 1).
            const f32 rest = n == std::round(n) ? 0.0f : t * std::sin(2.0f * kPi * n);
            return t + 0.5f * clampf(b, 0.0f, 1.0f) * (std::sin(2.0f * kPi * n * t) - rest);
        }
        case Interpolation::Cyclic: {
            if (b > 0.0f) return cyclic_shape_ease(t, a, b, c);
            const int cycles = std::clamp(static_cast<int>(std::round(a * 8.0f)), 0, 8);
            // An odd half-turn count reaches the next key with zero velocity.
            return 0.5f - 0.5f * std::cos(kPi * static_cast<f32>(2 * cycles + 1) * t);
        }
        case Interpolation::Random: {
            const int n = 2 + std::clamp(static_cast<int>(std::round(a * 30.0f)), 0, 30);
            const u32 seed = static_cast<u32>(std::clamp(c, 0.0f, 1.0f) * 65535.0f);
            const f32 p = t * static_cast<f32>(n);
            const int k = std::min(static_cast<int>(std::floor(p)), n - 1);
            auto level = [&](int i) { return i <= 0 ? 0.0f : i >= n ? 1.0f : ease_hash01(static_cast<u32>(i), seed); };
            const f32 l0 = level(k), l1 = level(k + 1);
            const f32 f = p - static_cast<f32>(k);
            const f32 smooth = clampf(b, 0.0f, 1.0f);
            // Suavização 0 = degrau (segura o nível); 1 = desliza o degrau inteiro
            // até o próximo. A transição ocupa o fim de cada degrau.
            if (smooth <= 0.0f) return l0;
            const f32 g = clampf((f - (1.0f - smooth)) / smooth, 0.0f, 1.0f);
            return l0 + (l1 - l0) * (g * g * (3.0f - 2.0f * g));
        }
        default: return t;
    }
}

/// Overshoot ("back") saindo de 0 e chegando em 1, passando de 1 no caminho.
/// Invertida = 1 − f(1 − t): recua abaixo de 0 antes de partir (antecipação).
[[nodiscard]] inline f32 overshoot_ease(f32 t, f32 amount, bool reverse) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const f32 s = clampf(amount, 0.0f, 1.0f) * kOvershootMaxStrength;
    const f32 u = (reverse ? 1.0f - t : t) - 1.0f;
    const f32 v = 1.0f + (s + 1.0f) * u * u * u + s * u * u;
    return reverse ? 1.0f - v : v;
}

/// Elástico (mola amortecida): a normalização pelo valor em t = 1 faz a curva
/// pousar EXATAMENTE em 1 no fim (com ciclos inteiros, 1 − e^{−k}).
[[nodiscard]] inline f32 elastic_ease(f32 t, f32 cycles01, f32 damping01, bool reverse) noexcept {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    const f32 n = ease_count(cycles01 * 8.0f, 1.0f, 8.0f);
    const f32 end = n == std::round(n) ? 1.0f : std::cos(2.0f * kPi * n);
    const f32 k = 2.0f + 16.0f * clampf(damping01, 0.0f, 1.0f);
    const f32 time = reverse ? 1.0f - t : t;
    const f32 v = (1.0f - std::exp(-k * time) * std::cos(2.0f * kPi * n * time)) / (1.0f - std::exp(-k) * end);
    return reverse ? 1.0f - v : v;
}

/// Easing nomeado. `t` já vem normalizado em [0,1] (progresso entre dois
/// keyframes). Devolve o fator de mistura.
[[nodiscard]] inline f32 apply_easing(Interpolation kind, f32 t,
                                      f32 bx1, f32 by1, f32 bx2, f32 by2) noexcept {
    switch (kind) {
        case Interpolation::Hold:      return 0.0f;
        case Interpolation::Linear:    return t;
        case Interpolation::EaseIn:    return t*t;
        case Interpolation::EaseOut:   return 1.0f - (1.0f-t)*(1.0f-t);
        case Interpolation::EaseInOut: return t < 0.5f ? 2.0f*t*t
                                                       : 1.0f - 2.0f*(1.0f-t)*(1.0f-t);
        case Interpolation::Bounce: {
            if (t <= 0.f) return 0.f;
            if (t >= 1.f) return 1.f;
            // Versioned parameters share the curve payload, preserving old
            // projects: by2=-10 opts into configurable ballistic rebounds.
            // The marker lies outside the editable Bezier range (-2..3).
            if (by2 == -10.f) {
                // Com fração, o último salto nasce aos poucos (altura e duração).
                const f32 bounces = ease_count(bx1 * 8.f, 1.f, 8.f);
                const int count = static_cast<int>(std::ceil(bounces));
                const f32 last = bounces - static_cast<f32>(count - 1);
                const f32 restitution = clampf(by1, 0.1f, 0.9f);
                const bool reverse = bx2 < 0.5f;
                const f32 time = reverse ? 1.f-t : t;
                f32 total = 1.f, r = restitution;
                for (int i=0; i<count; ++i, r*=restitution) total += 2.f*(i+1==count ? r*last : r);
                const f32 landing = 1.f/total;
                f32 value = (time/landing)*(time/landing);
                if (time >= landing) {
                    f32 start = landing; r = restitution;
                    value = 1.f;
                    for (int i=0; i<count; ++i, r*=restitution) {
                        const f32 power = i+1==count ? r*last : r;
                        const f32 span = 2.f*landing*power;
                        if (time <= start+span || i+1==count) {
                            const f32 u = clampf((time-start)/span,0.f,1.f);
                            value = 1.f-4.f*power*power*u*(1.f-u); break;
                        }
                        start += span;
                    }
                }
                return reverse ? 1.f-value : value;
            }
            if (t < 0.5f) return 4.f*t*t;
            // Three shrinking ballistic rebounds after the first landing.
            const f32 start = t < 0.75f ? 0.5f : (t < 0.9f ? 0.75f : 0.9f);
            const f32 span = t < 0.75f ? 0.25f : (t < 0.9f ? 0.15f : 0.1f);
            const f32 height = t < 0.75f ? 0.25f : (t < 0.9f ? 0.0625f : 0.015625f);
            const f32 u = (t-start)/span;
            return 1.f - 4.f*height*u*(1.f-u);
        }
        case Interpolation::Elastic: {
            if (by2 == kEaseParamMarker) return elastic_ease(t, bx1, by1, bx2 < 0.5f);
            if (t <= 0.f) return 0.f;
            if (t >= 1.f) return 1.f;
            // Damped oscillator, normalized to land exactly on the endpoint.
            return (1.f-std::exp(-6.f*t)*std::cos(6.f*kPi*t))/(1.f-std::exp(-6.f));
        }
        case Interpolation::Steps:
            if (by2 == kEaseParamMarker) return ease_cycle_curve(kind, t, bx1, by1, bx2);
            return std::floor(clampf(t, 0.f, 1.f)*4.f)*0.25f;
        case Interpolation::Repeat:
            return by2 == kEaseParamMarker ? ease_cycle_curve(kind, t, bx1, by1, bx2)
                                           : ease_cycle_curve(kind, t, kRepeatDefaultCount, 0.0f, 0.0f);
        case Interpolation::PingPong:
            return ease_cycle_curve(kind, t, by2 == kEaseParamMarker ? bx1 : kPingPongDefaultCount, 0.0f, 0.0f);
        case Interpolation::Wave:
            return by2 == kEaseParamMarker ? ease_cycle_curve(kind, t, bx1, by1, 0.0f)
                                           : ease_cycle_curve(kind, t, kWaveDefaultCycles, kWaveDefaultAmplitude, 0.0f);
        case Interpolation::Random:
            return by2 == kEaseParamMarker ? ease_cycle_curve(kind, t, bx1, by1, bx2)
                                           : ease_cycle_curve(kind, t, kRandomDefaultCount, kRandomDefaultSmooth, 0.0f);
        case Interpolation::Cyclic:
            return by2 == kEaseParamMarker ? ease_cycle_curve(kind, t, bx1, by1, bx2)
                                           : ease_cycle_curve(kind, t, kCyclicDefaultCount, 0.0f, 0.0f);
        case Interpolation::Overshoot:
            // Sem marcador (curva escolhida por um caminho que não grava os
            // parâmetros): o overshoot padrão, no sentido normal.
            return by2 == kEaseParamMarker ? overshoot_ease(t, bx1, bx2 < 0.5f)
                                           : overshoot_ease(t, kOvershootDefaultAmount, false);
        case Interpolation::Bezier:
        case Interpolation::CustomCurve:
            return cubic_bezier(bx1, by1, bx2, by2, t);
        case Interpolation::FreeCurve:
            // Os pontos moram na Track (Track::key_ease). Sem ela, a bézier
            // aproximada que o keyframe guarda.
            return cubic_bezier(clampf(bx1, 0.0f, 1.0f), by1, clampf(bx2, 0.0f, 1.0f), by2, t);
        case Interpolation::BounceLoop:
            return by2 == kEaseParamMarker ? bounce_loop_ease(t, bx1, by1, 0.0f)
                                           : bounce_loop_ease(t, kBounceLoopDefaultCount, kBounceLoopDefaultHeight, 0.0f);
        case Interpolation::BounceDecay:
            return by2 == kEaseParamMarker ? bounce_loop_ease(t, bx1, by1, bx2)
                                           : bounce_loop_ease(t, kBounceLoopDefaultCount, kBounceLoopDefaultHeight,
                                                              kBounceDecayDefaultDecay);
    }
    return t;
}

} // namespace aurea
