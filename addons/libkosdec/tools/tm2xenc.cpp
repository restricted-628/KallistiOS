/* Copyright (C) 2026 Joseph Black
 * Host TrueMotion 2X encoder and sequential AVI muxer for KOSdec.
 * Input: planar 4:2:0 at 30 fps and one 48 kHz stereo DK4 block per frame.
 */
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <limits>
#include <algorithm>
using namespace std;
namespace {
using B = uint8_t;
using V = vector<B>;
void be(V &v, uint32_t i, int n = 4) {
    while(n--)
        v.push_back(i >> (8 * n));
}
void rec(V &v, int tag, const V &b, unsigned mask = 0) {
    be(v, 0xa0000100 | tag);
    be(v, b.size());
    for(size_t i = 0; i < b.size(); i++)
        v.push_back(b[i] ^ (mask >> (24 - 8 * (i % 4))));
}
int lut[256], delta[128];
V dict;
int pairs[128][128];
void init() {
    for(int i = 0; i < 128; i++) {
        int j = (i + 1) / 2;
        delta[i] = (i % 2 ? 1 : -1) * (j < 32 ? j : 32 + 3 * (j - 32));
    }
    for(int d = 0; d < 256; d++) {
        int s = d >= 128 ? d - 256 : d;
        int mag = abs(s), k = mag < 32 ? mag : 32 + (mag - 32 + 1) / 3;
        lut[d] = min(63, k) * 2 - (s > 0);
    }
    dict = {128, 0, 0, 0, 0, 1, 0, 8};
    for(int i = 0; i < 256; i++) {
        if(i < 128) {
            dict.push_back(1);
            dict.push_back(i);
        } else if(i < 135) {
            dict.push_back(i - 126);
            dict.insert(dict.end(), i - 126, 0);
        } else if(i < 199) {
            dict.push_back(2);
            dict.push_back((i - 135) / 8);
            dict.push_back((i - 135) % 8);
        } else if(i < 255) {
            const int list[] = {19, 21, 12, 17, 18, 6, 9};
            int m = list[(i - 199) / 8];
            int n = 1 + (i - 199) % 8;
            if(n <= 4)
                pairs[m][n] = i;
            dict.push_back(2 * n > 8 ? 2 : 2 * n);
            for(int j = 0; j < (n > 4 ? 1 : n); j++) {
                dict.push_back(m);
                dict.push_back(n > 4 ? n - 4 : 0);
            }
        } else
            dict.push_back(0);
    }
    int n = dict.size() - 8;
    dict[3] = n >> 8;
    dict[4] = n;
}
// Bounded by the player's largest texture; active planes use W/H only.
constexpr int max_pixels = 1024 * 1024;
int W, H, L, NB;
B src[max_pixels * 3 / 2], old[max_pixels * 2], cur[max_pixels * 2];
// Bitstream mode, luma cell width/height, chroma cell width/height.
struct Grid {
    int m, x, y, c, d;
};
const Grid g[] = {{0, 0, 0, 0, 0},  {12, 8, 8, 8, 8}, {19, 4, 4, 8, 8}, {9, 4, 4, 4, 4},
                  {17, 2, 4, 4, 8}, {18, 4, 2, 8, 4}, {21, 2, 2, 8, 8}, {6, 2, 2, 4, 4},
                  {4, 2, 1, 4, 4},  {5, 1, 2, 4, 4},  {3, 1, 1, 4, 4},  {2, 1, 1, 2, 2}};
constexpr int NG = sizeof(g) / sizeof(g[0]);
struct Score {
    float err[NG];
    int dx, dy;
} sc[max_pixels / 64];
int choice[max_pixels / 64], cost[NG];
template <int D, int A, int B1> int energy(const B *p, int pitch) {
    int sum = 0;
    for(int r = 0; r < D; r += B1)
        for(int x = 0; x < D; x += A) {
            int a = 0;
            for(int i = 0; i < B1; i++)
                for(int j = 0; j < A; j++)
                    a += p[(r + i) * pitch + x + j];
            sum += a * a;
        }
    return sum / (A * B1);
}
static void score(int x, int y, bool key) {
    Score &q = sc[(y / 8) * (W / 8) + x / 8];
    q.dx = q.dy = 0;
    auto p = src + y * W + x;
    auto u = src + L + y * W / 4 + x / 2;
    auto v = u + L / 4;
    int full = energy<8, 1, 1>(p, W);
    int e88 = full - energy<8, 8, 8>(p, W), e44 = full - energy<8, 4, 4>(p, W);
    int e22 = full - energy<8, 2, 2>(p, W);
    auto chroma = [&](auto s, auto t) {
        return energy<4, s, t>(u, W / 2) + energy<4, s, t>(v, W / 2);
    };
    using one = integral_constant<int, 1>;
    using two = integral_constant<int, 2>;
    using four = integral_constant<int, 4>;
    int c = chroma(one(), one()), c88 = c - chroma(four(), four()), c44 = c - chroma(two(), two());
    float cw = 2.5f;
    float a[] = {numeric_limits<float>::infinity(),
                 e88 + cw * c88,
                 e44 + cw * c88,
                 e44 + cw * c44,
                 full - energy<8, 2, 4>(p, W) + cw * (c - chroma(two(), four())),
                 full - energy<8, 4, 2>(p, W) + cw * (c - chroma(four(), two())),
                 e22 + cw * c88,
                 e22 + cw * c44,
                 full - energy<8, 2, 1>(p, W) + cw * c44,
                 full - energy<8, 1, 2>(p, W) + cw * c44,
                 cw * c44,
                 0.f};
    // Previous-frame candidates are exact reconstructed pixels, not the source.
    if(!key) {
        auto probe = [&](int dx, int dy) {
            if(x + dx < 0 || x + dx > W - 8 || y + dy < 0 || y + dy > H - 8)
                return;
            auto ref = old + 2 * ((y + dy) * W + x + dx);
            int se = 0, ch = 0;
            for(int r = 0; r < 8; r++) {
                for(int j = 0; j < 8; j++) {
                    int d = p[r * W + j] - ref[2 * (r * W + j) + 1];
                    se += d * d;
                }
                if(r == 3 && se > a[0])
                    return;
                if(!(r & 1))
                    for(int j = 0; j < 4; j++) {
                        int du = u[r * W / 4 + j] - ref[2 * r * W + 4 * j],
                            dv = v[r * W / 4 + j] - ref[2 * r * W + 4 * j + 2];
                        ch += du * du + dv * dv;
                    }
            }
            float err = (se + cw * ch) * 1.18f + ((dx || dy) ? 85 : 0);
            if(err < a[0]) {
                q.dx = dx;
                q.dy = dy;
                a[0] = err;
            }
        };
        probe(0, 0);
        if(a[0] > 550) {
            probe(0, 1);
            probe(0, -1);
            probe(2, 0);
            probe(-2, 0);
            probe(0, 2);
            probe(0, -2);
            probe(4, 0);
            probe(-4, 0);
            if(a[0] > 1500) {
                probe(-2, 1);
                probe(2, 1);
                probe(-2, -1);
                probe(2, -1);
            }
        }
    }
    for(int i = 0; i < NG; ++i)
        q.err[i] = a[i];
}
// Trade measured block distortion against estimated symbol cost.
int choose(float price) {
    int total = 0;
    for(int j = 0; j < NB; ++j) {
        auto &q = sc[j];
        int pick = 0;
        float best = q.err[0] + price * ((q.dx || q.dy) ? 3 : 0);
        for(int i = 1; i < NG; i++) {
            float v = q.err[i] + cost[i] * price;
            if(v < best) {
                best = v;
                pick = i;
            }
        }
        choice[j] = pick;
        total += cost[pick] + (!pick && (q.dx || q.dy) ? 3 : 0);
    }
    return total;
}
int select_frame(int limit) {
    // The coarsest intra grid always fits at three symbols per block.
    limit = max(limit, 3 * NB);
    float lo = 9, hi = 16;
    while(choose(hi) > limit)
        hi *= 2;
    for(int n = 0; n < 9; n++) {
        float m = (lo + hi) / 2;
        if(choose(m) > limit)
            lo = m;
        else
            hi = m;
    }
    return choose(hi);
}
V encode(bool key) {
    // Reconstruct while emitting so motion probes see the same pixels as playback.
    V t;
    t.reserve(2 * L);
    for(int y = 0; y < H; y += 8) {
        int prev = 0, dx = 0, dy = 0;
        int *modes = choice + y / 8 * (W / 8);
        for(int i = 0; i < W / 8; i++) {
            int m = g[modes[i]].m;
            t.push_back(m);
            auto &q = sc[y / 8 * (W / 8) + i];
            int cp = !m, nx = cp ? q.dx : 0, ny = cp ? q.dy : 0;
            auto zig = [](int d) { return d >= 0 ? 2 * d : -2 * d - 1; };
            if(cp == prev && nx == dx && ny == dy)
                t.push_back(0);
            else {
                t.push_back(cp ? 2 : 1);
                t.push_back(zig(nx));
                t.push_back(zig(ny));
                prev = cp;
                dx = nx;
                dy = ny;
            }
        }
        for(int r = 0; r < 8; r++) {
            int acc[3] = {};
            int off = (y + r) * W;
            for(int i = 0; i < W / 8; i++) {
                Grid grid = g[modes[i]];
                int m = grid.m, x = i * 8;
                B *out = cur + 2 * (off + x);
                static const B grey[16] = {128, 128, 128, 128, 128, 128, 128, 128,
                                           128, 128, 128, 128, 128, 128, 128, 128};
                const B *up = y + r ? out - W * 2 : grey;
                if(!m) {
                    auto &q = sc[y / 8 * (W / 8) + i];
                    memcpy(out, old + 2 * (off + x + q.dx + q.dy * W), 16);
                    for(int k = 0; k < 3; k++) {
                        int j = k == 1 ? 15 : 12 + k;
                        acc[k] = out[j] - up[j];
                    }
                    continue;
                }
                int step = grid.x, cs = grid.c, ry = grid.y, rc = grid.d;
                if(r % ry) {
                    memcpy(out, up, 16);
                    acc[0] = acc[1] = acc[2] = 0;
                    continue;
                }
                auto add = [&](int k, int a, int b) {
                    int code = lut[B(a - b - acc[k])];
                    t.push_back(code);
                    acc[k] += delta[code];
                    return B(b + acc[k]);
                };
                if(r % rc)
                    acc[0] = acc[2] = 0;
                for(int j = 0; j < 8; j += step) {
                    if(j % cs == 0) {
                        if(r % rc == 0) {
                            for(int k : {0, 2}) {
                                const B *ptr =
                                    src + L + (k ? L / 4 : 0) + (y + r) * W / 4 + (x + j) / 2;
                                int total = 0;
                                for(int a = 0; a < rc / 2; a++)
                                    for(int b = 0; b < cs / 2; b++)
                                        total += ptr[a * W / 2 + b];
                                B col =
                                    add(k, (total + cs * rc / 8) / (cs * rc / 4), up[2 * j + k]);
                                for(int a = j; a < j + cs; a += 2)
                                    out[2 * a + k] = col;
                            }
                        } else
                            for(int a = j; a < j + cs; a++)
                                out[2 * a] = up[2 * a];
                    }
                    int sm = 0;
                    for(int a = 0; a < ry; a++)
                        for(int b = 0; b < step; b++)
                            sm += src[off + x + j + a * W + b];
                    B val = add(1, (sm + step * ry / 2) / (step * ry), up[j * 2 + 1]);
                    for(int a = j; a < j + step; a++)
                        out[2 * a + 1] = val;
                }
            }
        }
    }
    // Pack repeated mode pairs, zero runs and small residuals using the stream dictionary.
    V data(4);
    for(size_t i = 0; i < t.size();) {
        if(t[i] < 128 && i + 1 < t.size() && !t[i + 1] && pairs[t[i]][1]) {
            int n = 1;
            while(n < 4 && i + 2 * n + 1 < t.size() && t[i + 2 * n] == t[i] && !t[i + 2 * n + 1])
                ++n;
            data.push_back(pairs[t[i]][n]);
            i += 2 * n;
            continue;
        }
        int run = 0;
        while(run < 8 && i + run < t.size() && t[i + run] == 0)
            ++run;
        if(run >= 3) {
            data.push_back(126 + run);
            i += run;
        } else if(i + 1 < t.size() && t[i] < 8 && t[i + 1] < 8) {
            data.push_back(135 + 8 * t[i] + t[i + 1]);
            i += 2;
        } else
            data.push_back(t[i++]);
    }
    unsigned n = data.size() - 4, mask = n;
    for(int i = 0; i < 4; i++)
        data[i] = n >> (24 - 8 * i);
    for(int i = 0; i < 3; i++)
        mask = 2 * mask + (1 - ((mask ^ (mask >> 1) ^ (mask >> 21) ^ (mask >> 31)) & 1));
    V result;
    rec(result, 6, data);
    V h(18);
    h[0] = H >> 8;
    h[1] = H & 255;
    h[2] = W >> 8;
    h[3] = W & 255;
    h[4] = 1;
    h[5] = 25;
    h[8] = key ? 0 : 2;
    rec(result, 21, h, mask);
    rec(result, 9, V{8, B(W / 8), 1}, mask);
    if(key)
        for(int k = 0; k < 2; k++) {
            V a{B(k), 128};
            for(int d : delta)
                be(a, d, 2);
            rec(result, 2, a, mask);
        }
    for(auto a : g)
        rec(result, 11, V{B(a.m), 0, 1, B(a.m)}, mask);
    rec(result, 10, dict);
    return result;
}
FILE *dst;
const char *output;
void require(bool ok, const char *why) {
    if(ok)
        return;
    fprintf(stderr, "tm2xenc: %s\n", why);
    if(dst) {
        fclose(dst);
        remove(output);
    }
    exit(EXIT_FAILURE);
}
int number(const char *s, int high) {
    char *end = nullptr;
    long n = strtol(s, &end, 10);
    require(n > 0 && n <= high && !*end, "invalid positive integer or out of range");
    return int(n);
}
long length(FILE *in) {
    require(in && fseek(in, 0, SEEK_END) == 0, "cannot open or seek input");
    long size = ftell(in);
    require(size > 0 && fseek(in, 0, SEEK_SET) == 0, "empty or unreadable input");
    return size;
}
long pos() {
    long p = ftell(dst);
    require(p >= 0 && uint64_t(p) <= UINT32_MAX, "output position outside single-RIFF range");
    return p;
}
void write_bytes(const void *p, size_t n) {
    require(fwrite(p, 1, n, dst) == n, "write failed");
}
void tag(const char *s) {
    write_bytes(s, 4);
}
void u32(uint32_t n) {
    const B bytes[] = {B(n), B(n >> 8), B(n >> 16), B(n >> 24)};
    write_bytes(bytes, 4);
}
void zeros(int n) {
    while(n--)
        u32(0);
}
long start(const char *s) {
    tag(s);
    long p = pos();
    u32(0);
    return p;
}
void end(long p) {
    long q = pos();
    require(fseek(dst, p, SEEK_SET) == 0, "cannot seek to chunk length");
    u32(q - p - 4);
    require(fseek(dst, q, SEEK_SET) == 0, "cannot finish chunk");
    if(q & 1)
        require(putc(0, dst) != EOF, "cannot pad chunk");
}
constexpr int fps = 30, block_bytes = 1607;
void headers(int count) {
    auto hd = start("LIST");
    tag("hdrl");
    auto ah = start("avih");
    u32(1000000 / fps);
    zeros(3);
    u32(count);
    u32(0);
    u32(2);
    u32(0);
    u32(W);
    u32(H);
    zeros(4);
    end(ah);
    auto stream = start("LIST");
    tag("strl");
    auto st = start("strh");
    tag("vids");
    tag("TM2X");
    zeros(3);
    u32(1);
    u32(fps);
    u32(0);
    u32(count);
    zeros(4);
    u32(W | (H << 16));
    end(st);
    auto vf = start("strf");
    u32(40);
    u32(W);
    u32(H);
    u32(0x100001);
    tag("TM2X");
    u32(2 * L);
    zeros(4);
    end(vf);
    end(stream);
    stream = start("LIST");
    tag("strl");
    st = start("strh");
    tag("auds");
    zeros(4);
    u32(block_bytes);
    u32(block_bytes * fps);
    u32(0);
    u32(count);
    u32(block_bytes);
    u32(0);
    u32(block_bytes);
    zeros(2);
    end(st);
    auto af = start("strf");
    u32(0x20061);
    u32(48000);
    u32(block_bytes * fps);
    u32(0x40000 + block_bytes);
    u32(1600 * 65536 + 2);
    end(af);
    end(stream);
    end(hd);
}
} // namespace
int main(int argc, char **v) {
    require(argc == 6 || argc == 7,
            "usage: tm2xenc width height frames.yuv audio.dk4 output.avi [target-bytes]");
    W = number(v[1], 1024);
    H = number(v[2], 1024);
    require(!(W % 8 || H % 8), "width and height must be multiples of 8");
    L = W * H;
    NB = L / 64;
    const int target = argc == 7 ? number(v[6], 4 * 1024 * 1024) : 33100;
    require(target >= 4096, "target must be at least 4096 bytes");
    const int limit = target - 2800;
    FILE *video = fopen(v[3], "rb"), *audio = fopen(v[4], "rb");
    const size_t picture_bytes = L * 3 / 2;
    const uint64_t bytes = length(video);
    require(bytes % picture_bytes == 0 && bytes / picture_bytes <= UINT32_MAX / block_bytes,
            "invalid YUV length");
    const int count = int(bytes / picture_bytes);
    require(uint64_t(length(audio)) == uint64_t(count) * block_bytes,
            "need one stereo DK4 block per frame");
    output = v[5];
    dst = fopen(output, "wbx");
    require(dst, "cannot create new output file");
    init();
    for(int i = 1; i < NG; i++) {
        auto a = g[i];
        cost[i] = 64 / (a.x * a.y) + 128 / (a.c * a.d) + (a.x == 1 ? 15 : 0);
    }
    auto root = start("RIFF");
    tag("AVI ");
    headers(count);
    auto mov = start("LIST");
    tag("movi");
    V pcm(block_bytes);
    size_t peak = 0;
    // Carry bounded spare bytes across frames. Retry large frames at a lower
    // symbol budget, but never discard frames or change the audio clock.
    int credit = 0;
    for(int i = 0; i < count; i++) {
        require(fread(src, 1, picture_bytes, video) == picture_bytes, "short video read");
        require(fread(pcm.data(), 1, pcm.size(), audio) == pcm.size(), "short audio read");
        require(pcm[2] <= 88 && !pcm[3] && pcm[6] <= 88 && !pcm[7], "invalid DK4 channel state");
        bool key = i % 150 == 0;
        for(int y = 0; y < H; y += 8)
            for(int x = 0; x < W; x += 8)
                score(x, y, key);
        int cap = limit, allow = target + min(2600, credit);
        int costUsed = select_frame(cap);
        V frame = encode(key);
        for(int n = 0; n < 4 && int(frame.size()) > allow; n++) {
            cap = max(min(9000, limit), int(int64_t(costUsed) * (allow - 900) / int(frame.size())));
            costUsed = select_frame(cap);
            frame = encode(key);
        }
        credit = clamp(credit + target - int(frame.size()), -2500, 18000);
        memcpy(old, cur, L * 2);
        peak = max(peak, frame.size());
        auto picture = start("00dc");
        write_bytes(frame.data(), frame.size());
        end(picture);
        auto sound = start("01wb");
        write_bytes(pcm.data(), pcm.size());
        end(sound);
    }
    end(mov);
    end(root);
    long size = pos();
    fclose(video);
    fclose(audio);
    int rc = fclose(dst);
    dst = nullptr;
    if(rc)
        remove(output);
    require(!rc, "output close failed");
    printf("TM2X frames=%d fps=%d bytes=%ld peak=%zu\n", count, fps, size, peak);
}
