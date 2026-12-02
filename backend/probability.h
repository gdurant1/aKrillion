// probability.h - SIMPLE STUB so the server compiles and runs.
// Replace it with the real probability code (Part 1) when it is ready.
// Keep these names, or change gameState.h and main.cpp to match:
//   enum class square { floor, mine }
//   struct treeNode { label, left, right }
//   double stretchSurvival(int level)
//   vector<square> rollStretch(int level, mt19937& rng)
//   vector<vector<double>> dpTable()
//   vector<treeNode> recursionTree(int level)
//
// Stub rules: each square has the same chance of a mine, 5% at level 1 and
// 1% more per level (at most 30%). The last square (the checkpoint) is always safe.
#pragma once
#include <cstdio>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#include "config.h"

using namespace std;

namespace probability {

enum class square { floor, mine };

// One node of the recursion tree, for BRIDGES. left/right are indexes into
// the list (-1 = no child), and a child always comes after its parent.
struct treeNode {
    string label;
    int left = -1;
    int right = -1;
};

// Chance that one square has a mine at this level.
inline double mineChance(int level) {
    double chance = 0.05 + 0.01 * (level - 1);
    if (chance > 0.30) chance = 0.30;
    if (chance < 0.0) chance = 0.0;
    return chance;
}

// DP cache: cache()[level - 1][n] = chance of surviving n squares.
// -1 means "not computed yet" (BRIDGES shows it gray).
inline vector<vector<double>>& cache() {
    static vector<vector<double>> table;
    return table;
}

// Several players use the cache at once, so it is locked.
inline mutex& cacheMutex() {
    static mutex m;
    return m;
}

// Recursion: surviving n squares = surviving n - 1 squares, then square n is safe.
// The answer is saved in the cache so each value is computed only once.
// Call with cacheMutex() locked.
inline double survive(int level, int n) {
    vector<vector<double>>& table = cache();
    while (static_cast<int>(table.size()) < level) {
        table.push_back(vector<double>(wager::STRETCH_LENGTH, -1.0));
    }
    if (table[level - 1][n] >= 0.0) {
        return table[level - 1][n];
    }
    double result = 1.0;
    if (n > 0) {
        result = survive(level, n - 1) * (1.0 - mineChance(level));
    }
    table[level - 1][n] = result;
    return result;
}

// Chance of walking through a whole stretch (every square but the checkpoint).
inline double stretchSurvival(int level) {
    if (level < 1) level = 1;
    lock_guard<mutex> lock(cacheMutex());
    return survive(level, wager::STRETCH_LENGTH - 1);
}

// Rolls the 10 hidden squares of a stretch. The last one never has a mine.
inline vector<square> rollStretch(int level, mt19937& rng) {
    vector<square> squares(wager::STRETCH_LENGTH, square::floor);
    uniform_real_distribution<double> roll(0.0, 1.0);
    for (int i = 0; i < wager::STRETCH_LENGTH - 1; ++i) {
        if (roll(rng) < mineChance(level)) {
            squares[i] = square::mine;
        }
    }
    return squares;
}

// A copy of the DP cache, for BRIDGES.
inline vector<vector<double>> dpTable() {
    lock_guard<mutex> lock(cacheMutex());
    return cache();
}

// The recursion behind one level's survival chance, for BRIDGES.
// Each S(n) node has S(n - 1) on the left and "square n is safe" on the right.
inline vector<treeNode> recursionTree(int level) {
    if (level < 1) level = 1;
    lock_guard<mutex> lock(cacheMutex());
    survive(level, wager::STRETCH_LENGTH - 1);   // makes sure the row is filled

    vector<treeNode> nodes;
    char text[64];
    int parent = -1;
    for (int n = wager::STRETCH_LENGTH - 1; n >= 0; --n) {
        snprintf(text, sizeof text, "S(%d) = %.1f%%", n, cache()[level - 1][n] * 100.0);
        treeNode node;
        node.label = text;
        nodes.push_back(node);
        const int me = static_cast<int>(nodes.size()) - 1;
        if (parent >= 0) {
            nodes[parent].left = me;
        }
        if (n > 0) {
            snprintf(text, sizeof text, "square %d safe = %.1f%%", n, (1.0 - mineChance(level)) * 100.0);
            treeNode leaf;
            leaf.label = text;
            nodes.push_back(leaf);
            nodes[me].right = static_cast<int>(nodes.size()) - 1;
        }
        parent = me;
    }
    return nodes;
}

}  // namespace probability