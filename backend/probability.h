#pragma once
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "config.h"

using namespace std;

namespace probability {

enum class square { floor, mine };

struct treeNode {
    string label;
    int left = -1;
    int right = -1;
};

// chance of a mine on one square at this level
inline double mineChance(int level) {
    double chance = 0.05 + 0.01 * (level - 1);
    if (chance > 0.30) chance = 0.30;
    if (chance < 0.0) chance = 0.0;
    return chance;
}

using dpCache = vector<vector<double>>;

// chance of surviving n squares, saved in the table
inline double survive(dpCache& table, int level, int n) {
    while (static_cast<int>(table.size()) < level) {
        table.push_back(vector<double>(wager::STRETCH_LENGTH, -1.0));
    }
    if (table[level - 1][n] >= 0.0) {
        return table[level - 1][n];
    }
    double result = 1.0;
    if (n > 0) {
        result = survive(table, level, n - 1) * (1.0 - mineChance(level));
    }
    table[level - 1][n] = result;
    return result;
}

// chance of surviving a whole stretch
inline double stretchSurvival(dpCache& table, int level) {
    if (level < 1) level = 1;
    return survive(table, level, wager::STRETCH_LENGTH - 1);
}

// rolls the hidden squares; the last one is always safe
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

// builds the recursion tree for bridges
inline vector<treeNode> recursionTree(dpCache& table, int level) {
    if (level < 1) level = 1;
    survive(table, level, wager::STRETCH_LENGTH - 1);

    vector<treeNode> nodes;
    char text[64];
    int parent = -1;
    for (int n = wager::STRETCH_LENGTH - 1; n >= 0; --n) {
        snprintf(text, sizeof text, "S(%d) = %.1f%%", n, table[level - 1][n] * 100.0);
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

}
