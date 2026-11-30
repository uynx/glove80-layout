#undef NDEBUG
#include "../src/kl.hpp"
#include "../src/model.hpp"
#include <cassert>
#include <cstdio>
#include <sstream>

using namespace kl;

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

static double find2(const std::vector<Gram2>& v, char a, char b) {
    for (auto& g : v)
        if (g.a == char_index(a) && g.b == char_index(b)) return g.f;
    return 0;
}

static double find3(const std::vector<Gram3>& v, char a, char b, char c) {
    for (auto& g : v)
        if (g.a == char_index(a) && g.b == char_index(b) && g.c == char_index(c)) return g.f;
    return 0;
}

static void counts_tiny_text() {
    Ngrams n = count("Ab a");
    assert(near(n.mono[char_index('a')], 0.5));
    assert(near(n.mono[char_index('b')], 0.25));
    assert(near(find2(n.bi, 'a', 'b'), 0.25));
    assert(near(find2(n.bi, 'b', ' '), 0.25));
    assert(near(find2(n.bi, ' ', 'a'), 0.25));
    assert(n.bi.size() == 3);
    assert(near(find2(n.skip, 'a', ' '), 0.25));
    assert(near(find2(n.skip, 'b', 'a'), 0.25));
    assert(near(find3(n.tri, 'a', 'b', ' '), 0.25));
    assert(near(find3(n.tri, 'b', ' ', 'a'), 0.25));
}

static void unknown_byte_breaks_context() {
    Ngrams n = count("ab\x01" "ab");
    assert(n.bi.size() == 1);
    assert(near(find2(n.bi, 'a', 'b'), 0.5));
    assert(n.skip.empty() && n.tri.empty());
}

static void pruning_keeps_most_frequent_trigrams() {
    // trigrams: aaa x3, aab x1, aba x1 out of 5
    Ngrams n = count("aaaaaba");
    prune_trigrams(n, 0.6);
    assert(n.tri.size() == 1 && near(find3(n.tri, 'a', 'a', 'a'), 3.0 / 7));
    n = count("aaaaaba");
    prune_trigrams(n, 0.61);
    assert(n.tri.size() == 2);
}

static Model toy(int n) {
    Model m;
    m.nslots = m.nphys = n;
    for (int s = 0; s < n; s++) m.phys.push_back(s);
    m.mono.assign(n, 0);
    m.bi.assign(n * n, 0);
    m.skip.assign(n * n, 0);
    m.tri.assign(n * n * n, 0);
    m.allowed.assign(ALPHA.size() * n, 0);
    m.pinned.assign(ALPHA.size(), -1);
    return m;
}

static void toy_score_matches_hand_computation() {
    Model m = toy(4);
    m.mono = {1, 2, 3, 4};
    m.bi[0 * 4 + 1] = 10;
    Scorer s(m, count("ab"));
    std::vector<int> pos(ALPHA.size(), -1);
    pos[char_index('a')] = 0, pos[char_index('b')] = 1;
    // mono 0.5*1 + 0.5*2, bigram ab 0.5*10
    assert(near(s.score(pos), 6.5));

    Model m3 = toy(4);
    m3.bi[0 * 4 + 1] = 1, m3.bi[1 * 4 + 2] = 2, m3.skip[0 * 4 + 2] = 3, m3.tri[(0 * 4 + 1) * 4 + 2] = 6;
    Scorer s3(m3, count("abc"));
    pos[char_index('c')] = 2;
    // each n-gram occurs once in 3 characters: (1 + 2 + 3 + 6) / 3
    assert(near(s3.score(pos), 4));
}

static Model random_toy(int n, const std::string& text, std::mt19937_64& rng) {
    std::uniform_real_distribution<float> u(-1, 3);
    Model m = toy(n);
    for (auto* t : {&m.mono, &m.bi, &m.skip, &m.tri})
        for (auto& v : *t) v = u(rng);
    for (char c : text)
        for (int s = 0; s < n; s++) m.allowed[char_index(c) * n + s] = 1;
    return m;
}

static void swap_delta_matches_full_rescore() {
    std::mt19937_64 rng(1);
    const std::string text = "the quick brown fox jumps over the lazy dog, then again!";
    Model m = random_toy(40, text, rng);
    for (char c = 'a'; c <= 'z'; c++)
        for (int s = 30; s < 40; s++) m.allowed[char_index(c) * 40 + s] = 0;
    for (int s = 0; s < 40; s++) m.allowed[char_index(' ') * 40 + s] = 0;
    m.pinned[char_index(' ')] = 39;
    Scorer sc(m, count(text));
    Layout L = random_layout(m, rng);
    auto slots = movable_slots(m);
    double running = sc.score(L.pos);
    int done = 0;
    while (done < 100000) {
        int s1 = slots[rng() % slots.size()], s2 = slots[rng() % slots.size()];
        if (!valid_swap(m, L, s1, s2)) continue;
        double d = sc.swap(L, s1, s2);
        if (rng() % 2) running += d;
        else sc.swap(L, s1, s2);
        done++;
    }
    assert(L.pos[char_index(' ')] == 39);
    for (char c = 'a'; c <= 'z'; c++)
        if (L.pos[char_index(c)] >= 0) assert(L.pos[char_index(c)] < 30);
    assert(std::fabs(running - sc.score(L.pos)) < 1e-6);
}

static void anneal_finds_brute_force_optimum() {
    std::mt19937_64 rng(7);
    const std::string text = "abacabadabacabaeefgghhiijjjbcadhefgijabjihgfedcba";
    Model m = random_toy(10, text, rng);
    Scorer sc(m, count(text));
    std::vector<int> slots{0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, pos(ALPHA.size(), -1);
    double best = 1e18;
    do {
        for (int k = 0; k < 10; k++) pos[char_index('a' + k)] = slots[k];
        best = std::min(best, sc.score(pos));
    } while (std::next_permutation(slots.begin(), slots.end()));
    Result r = anneal(sc, rng, 400000);
    assert(near(r.score, best));
}

static bool close(double a, double b) { return std::fabs(a - b) < 1e-6; }

static void qwerty_letters_land_on_touch_typing_fingers() {
    Model m = build_model(Weights{}, "free", true);
    std::istringstream in("base:\n"
                          "· · · · · ·   · · · · · ·\n"
                          "⇥ q w e r t   y u i o p ·\n"
                          "⎋ a s d f g   h j k l · ·\n"
                          "· z x c v b   n m · · · ·\n");
    Layout L = parse_layout(m, in, true);
    enum { LEFT, RIGHT };
    enum { PINKY, RING, MIDDLE, INDEX };
    struct { int hand, finger; const char* letters; } touch[] = {
        {LEFT, PINKY, "qaz"}, {LEFT, RING, "wsx"}, {LEFT, MIDDLE, "edc"}, {LEFT, INDEX, "rfvtgb"},
        {RIGHT, INDEX, "yhnujm"}, {RIGHT, MIDDLE, "ik"}, {RIGHT, RING, "ol"}, {RIGHT, PINKY, "p"},
    };
    for (auto& t : touch)
        for (const char* c = t.letters; *c; c++) {
            int p = L.pos[char_index(*c)];
            assert(p >= 0 && p < NP && hand_of(p) == t.hand && finger(p) == t.finger);
        }
}

static void letters_stay_on_base_and_firmware_keys_stay_free() {
    Model m = build_model(Weights{}, "free", false);
    const int S = m.nslots;
    auto open = [&](char c, int s) { return m.allowed[char_index(c) * S + s] != 0; };
    int tab = key(0, 1, 0), esc = key(0, 2, 0);
    for (char c : ALPHA) assert(!open(c, tab) && !open(c, esc));
    for (int s = 0; s < S; s++) {
        for (char c = 'a'; c <= 'z'; c++) assert(!open(c, s) || (s < NP && !is_thumb(s)));
        for (char c = '0'; c <= '9'; c++) assert(!open(c, s) || s >= NP);
    }
    assert(open('e', key(0, 2, 3)) && open('7', NP + key(1, 2, 3)));
    for (char c : {' ', '\n'}) {
        int s = m.pinned[char_index(c)];
        assert(s >= 0 && s < NP && is_thumb(s) && hand_of(s) == 1);
    }
}

static void same_finger_bigram_costs_weight_times_distance() {
    Weights w;
    w.sfb = 4;
    Model m = build_model(w, "free", false);
    auto bi = [&](int a, int b) { return m.bi[a * m.nslots + b]; };
    int home = key(0, 2, 4), top = key(0, 1, 4), bottom = key(0, 3, 4), top_inner = key(0, 1, 5);
    assert(close(bi(home, top), 4));
    assert(close(bi(top, bottom), 8));
    assert(close(bi(home, top_inner), 4 * std::sqrt(2.0)));
    assert(bi(home, key(1, 1, 4)) == 0);
}

static void rolls_earn_no_bonus_across_layers() {
    Weights w;
    w.inroll = -0.6, w.outroll = -0.3, w.ring_pinky = 0.5, w.roll3 = -0.3, w.layer_switch = 1.5;
    Model m = build_model(w, "free", false);
    const int S = m.nslots;
    auto bi = [&](int a, int b) { return m.bi[a * S + b]; };
    auto tri = [&](int a, int b, int c) { return m.tri[(size_t(a) * S + b) * S + c]; };
    int pinky = key(0, 2, 1), ring = key(0, 2, 2), middle = key(0, 2, 3), pointer = key(0, 2, 4);
    assert(close(bi(ring, middle), -0.6));
    assert(close(bi(middle, ring), -0.3));
    assert(close(bi(pinky, ring), -0.6 * 0.5));
    assert(close(bi(ring, NP + middle), 1.5));
    assert(close(bi(NP + ring, middle), 1.5));
    assert(close(tri(ring, middle, pointer), -0.3));
    assert(tri(ring, NP + middle, pointer) == 0);
}

static void layout_text_round_trips() {
    Model m = build_model(Weights{}, "free", false);
    std::mt19937_64 rng(3);
    Layout L = random_layout(m, rng);
    std::stringstream text;
    print_layout(L, text);
    assert(parse_layout(m, text).pos == L.pos);
}

int main() {
    counts_tiny_text();
    unknown_byte_breaks_context();
    pruning_keeps_most_frequent_trigrams();
    toy_score_matches_hand_computation();
    swap_delta_matches_full_rescore();
    anneal_finds_brute_force_optimum();
    qwerty_letters_land_on_touch_typing_fingers();
    letters_stay_on_base_and_firmware_keys_stay_free();
    same_finger_bigram_costs_weight_times_distance();
    rolls_earn_no_bonus_across_layers();
    layout_text_round_trips();
    std::puts("ok");
}
