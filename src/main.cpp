#include "kl.hpp"
#include "model.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

using namespace kl;

void print_stats(const Scorer& sc, const Weights& w, const Layout& L) {
    Geo g{w};
    const auto& n = sc.n;
    auto P = [&](int c) { return L.pos[c] % NP; };
    auto Lr = [&](int c) { return L.pos[c] / NP; };
    double effort = 0, left = 0, keys = 0, fingers[10] = {};
    for (size_t c = 0; c < n.mono.size(); c++) {
        if (n.mono[c] == 0 || is_thumb(P(c))) continue;
        effort += n.mono[c] * EFFORT[row_of(P(c))][col_of(P(c))];
        keys += n.mono[c];
        if (hand_of(P(c)) == 0) left += n.mono[c];
        fingers[hand_of(P(c)) * 5 + finger(P(c))] += n.mono[c];
    }
    double sfb = 0, in = 0, out = 0, sc_ = 0, half = 0, wide = 0, lsb = 0, alt = 0, presses = 0;
    for (auto& b : n.bi) {
        int a = P(b.a), c = P(b.b);
        if (g.sfb(a, c)) sfb += b.f;
        if (g.same_hand_pair(a, c) && !g.cramped(a, c) && !g.lsb(a, c) && Lr(b.a) == Lr(b.b)) (finger(c) > finger(a) ? in : out) += b.f;
        if (g.scissor(a, c)) sc_ += b.f;
        if (g.half_scissor(a, c)) half += b.f;
        if (g.wide_jump(a, c)) wide += b.f;
        if (g.lsb(a, c)) lsb += b.f;
        if (!is_thumb(a) && !is_thumb(c) && hand_of(a) != hand_of(c)) alt += b.f;
        if (Lr(b.a) == 0 && Lr(b.b) == 1) presses += b.f;
    }
    double sfs = 0, roll3 = 0, red = 0, bad = 0;
    for (auto& s : n.skip)
        if (g.sfb(P(s.a), P(s.b))) sfs += s.f;
    for (auto& t : n.tri) {
        int k = g.trigram(P(t.a), P(t.b), P(t.c));
        if (k == 1 && Lr(t.a) == Lr(t.b) && Lr(t.b) == Lr(t.c)) roll3 += t.f;
        if (Lr(t.a) == 1 && Lr(t.c) == 1 && is_thumb(P(t.b))) presses -= t.f;
        if (k == 2) red += t.f;
        if (k == 3) bad += t.f;
    }
    auto pct = [](double x) { return 100 * x; };
    std::printf("score %.5f\n", sc.score(L.pos));
    std::printf("effort/char %.3f   left hand %.1f%%\n", effort / keys, pct(left / keys));
    std::printf("sfb %.2f%%  sfs %.2f%%  scissor %.2f%%  half scissor %.2f%%  wide jump %.2f%%  lsb %.2f%%\n", pct(sfb), pct(sfs), pct(sc_), pct(half), pct(wide), pct(lsb));
    std::printf("inroll %.2f%%  outroll %.2f%%  alternate %.2f%%\n", pct(in), pct(out), pct(alt));
    std::printf("roll3 %.2f%%  redirect %.2f%%  bad redirect %.2f%%\n", pct(roll3), pct(red), pct(bad));
    std::printf("layer key presses %.2f per 100 chars\n", pct(presses));
    std::printf("finger load (L pinky..index, R index..pinky):");
    for (int f : {0, 1, 2, 3, 8, 7, 6, 5}) std::printf(" %.1f", pct(fingers[f] / keys));
    std::printf("\n");
}

Result optimize(const Scorer& sc, int threads, int restarts, long iters, uint64_t seed) {
    std::atomic<int> next{0};
    std::mutex mu;
    Result best{{}, 1e300};
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; t++)
        pool.emplace_back([&] {
            for (int k; (k = next++) < restarts;) {
                std::mt19937_64 rng(seed + k);
                Result r = anneal(sc, rng, iters);
                std::lock_guard<std::mutex> lock(mu);
                bool better = r.score < best.score;
                if (better) best = r;
                std::fprintf(stderr, "restart %3d  %.5f%s\n", k, r.score, better ? "  best" : "");
            }
        });
    for (auto& th : pool) th.join();
    return best;
}

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + path);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int usage() {
    std::fprintf(stderr,
                 "usage: kl opt CORPUS [-t threads] [-r restarts] [-n iters] [-s seed] [-c trigram coverage]\n"
                 "              [-d free|home|numpad-left|numpad-right] [-f LAYOUT (keep its letters)] [-w name=value]...\n"
                 "       kl score CORPUS LAYOUT [-w name=value]...\n");
    return 2;
}

int main(int argc, char** argv) try {
    if (argc < 3) return usage();
    std::string cmd = argv[1];
    std::vector<std::string> pos;
    int threads = std::thread::hardware_concurrency(), restarts = 0;
    double coverage = 0.98;
    std::string digits = "free", fix;
    long iters = 2'000'000;
    uint64_t seed = 1;
    Weights w;
    auto weights = w.table();
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&] { if (i + 1 >= argc) throw std::runtime_error("missing value for " + a); return std::string(argv[++i]); };
        if (a == "-t") threads = std::stoi(val());
        else if (a == "-r") restarts = std::stoi(val());
        else if (a == "-n") iters = std::stol(val());
        else if (a == "-s") seed = std::stoull(val());
        else if (a == "-c") coverage = std::stod(val());
        else if (a == "-d") digits = val();
        else if (a == "-f") fix = val();
        else if (a == "-w") {
            auto kv = val();
            auto eq = kv.find('=');
            if (eq == std::string::npos || !weights.count(kv.substr(0, eq))) throw std::runtime_error("unknown weight " + kv);
            *weights[kv.substr(0, eq)] = std::stod(kv.substr(eq + 1));
        } else pos.push_back(a);
    }
    if (restarts == 0) restarts = threads;
    bool scoring = cmd == "score";
    std::vector<std::pair<int, int>> fixed;
    if (!fix.empty()) {
        std::ifstream f(fix);
        if (!f) throw std::runtime_error("cannot read " + fix);
        Layout F = parse_layout(build_model(w, digits, false), f, true);
        for (int c = char_index('a'); c <= char_index('z'); c++)
            if (F.pos[c] >= 0) fixed.push_back({c, F.pos[c]});
    }
    Model m = build_model(w, scoring ? "free" : digits, scoring, fixed);
    Ngrams full = count(slurp(pos.at(0))), grams = full;
    prune_trigrams(grams, coverage);
    Scorer sc(m, std::move(grams)), exact(m, std::move(full));
    if (cmd == "opt" && pos.size() == 1) {
        auto t0 = std::chrono::steady_clock::now();
        Result r = optimize(sc, threads, restarts, iters, seed);
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::fprintf(stderr, "%.1f s, %.2fM swaps/s\n", secs, restarts * double(iters) / secs / 1e6);
        print_layout(r.layout, std::cout);
        print_stats(exact, w, r.layout);
    } else if (cmd == "score" && pos.size() == 2) {
        std::ifstream f(pos[1]);
        if (!f) throw std::runtime_error("cannot read " + pos[1]);
        Layout L = parse_layout(m, f);
        print_layout(L, std::cout);
        print_stats(exact, w, L);
    } else {
        return usage();
    }
} catch (const std::exception& e) {
    std::fprintf(stderr, "kl: %s\n", e.what());
    return 1;
}
