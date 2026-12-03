#pragma once
// probability.h  (Adam: Probability, Recursion, Dynamic Programming)
//
// Everything about mines and odds lives here. Other files only call:
//   stretchSurvival(dp, level)  -> the odds shown before a wager   (gameState.h)
//   rollStretch(level, rng)     -> places the 10 hidden squares    (gameState.h)
//   recursionTree(dp, level)    -> the tree drawn by BRIDGES       (main.cpp)
// Everything else in this file is extra math built on top of those.
//
// Positions inside one stretch go 0..10. Position 0 is the checkpoint the
// player starts on, and position 10 is the next checkpoint. Landing on
// position k means stepping on squares[k - 1]. Squares 1..9 can hold a mine,
// square 10 (the checkpoint) never does.

#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "config.h"

using namespace std;

namespace probability {

enum class square { floor, mine };

// one node of the tree that BRIDGES draws (left and right are indexes, -1 = none)
struct treeNode {
    string label;
    int left = -1;
    int right = -1;
};

// ---------------------------------------------------------------------------
// 1) PROBABILITY: the chance of a mine
// ---------------------------------------------------------------------------

// a mine right after a mine is this many times as likely (0.5 = half as likely)
inline constexpr double AFTER_MINE_FACTOR = 0.5;

// p = chance of a mine on a square after a SAFE square, at this level.
// level 1 = 5%, +1% per level, never above 30%
inline double mineChance(int level) {
    double chance = 0.05 + 0.01 * (level - 1);
    if (chance > 0.30) chance = 0.30;
    if (chance < 0.0) chance = 0.0;
    return chance;
}

// q = chance of a mine on a square right after a MINE (conditional probability)
inline double mineAfterMine(int level) {
    return mineChance(level) * AFTER_MINE_FACTOR;
}

// ---------------------------------------------------------------------------
// 2) GRAPH THEORY: the Markov chain
//
// The squares form a Markov chain: a graph with two states (vertices),
// Safe and Mine, and weighted arrows (edges) between them. The weight of an
// arrow is the chance of moving to that state on the next square.
//
//            P(S->S) = 1-p                    P(M->M) = q
//               ___                              ___
//              |   v      P(S->M) = p           |   v
//              [Safe] ----------------------> [Mine]
//                 ^  <----------------------    |
//                 |       P(M->S) = 1-q         |
//
// The next square only depends on the square right before it.
// ---------------------------------------------------------------------------

// chance of going from state "from" to state "to" in one square
inline double transition(int level, square from, square to) {
    double toMine = mineChance(level);                       // from Safe
    if (from == square::mine) toMine = mineAfterMine(level); // from Mine
    if (to == square::mine) return toMine;
    return 1.0 - toMine;
}

// WALK: chance the next square is safe, given we are standing on a safe one
inline double safeAfterWalk(int level) {
    return transition(level, square::floor, square::floor);
}

// JUMP: chance the square 2 ahead is safe, given we stand on a safe one.
// We skip the middle square, so we add up both ways it could have gone
// (law of total probability, same as squaring the transition matrix):
//   middle safe then safe   +   middle mine then safe
inline double safeAfterJump(int level) {
    const double viaSafe = transition(level, square::floor, square::floor) *
                           transition(level, square::floor, square::floor);
    const double viaMine = transition(level, square::floor, square::mine) *
                           transition(level, square::mine, square::floor);
    return viaSafe + viaMine;
}

// ---------------------------------------------------------------------------
// 3) RECURSION + DP: the odds shown before every wager
//
// S(n) = chance of walking onto n squares in a row and surviving all of them
//   S(0) = 1                         (base case: no squares, nothing can go wrong)
//   S(n) = S(n-1) * P(Safe -> Safe)  (survived n-1 squares, so we stand on a
//                                     safe square, and the next one must be safe)
//
// The table dp[level-1][n] saves every S(n) the first time it is computed
// (memoization), so asking again later costs O(1).
// Big-O: first call O(n) time (n calls, one per square), O(n) space.
// ---------------------------------------------------------------------------

using dpCache = vector<vector<double>>;

inline double survive(dpCache& table, int level, int n) {
    // make room for this level in the table (-1 means "not computed yet")
    while (static_cast<int>(table.size()) < level) {
        table.push_back(vector<double>(wager::STRETCH_LENGTH, -1.0));
    }
    // DP: already computed? return the saved answer
    if (table[level - 1][n] >= 0.0) {
        return table[level - 1][n];
    }
    double result = 1.0;                                               // base case
    if (n > 0) {
        result = survive(table, level, n - 1) * safeAfterWalk(level);  // recursive case
    }
    table[level - 1][n] = result;                                      // save it
    return result;
}

// odds for a whole stretch: walk onto the 9 squares that can hold a mine
// (the 10th square is the checkpoint, which is always safe)
inline double stretchSurvival(dpCache& table, int level) {
    if (level < 1) level = 1;
    return survive(table, level, wager::STRETCH_LENGTH - 1);
}

// ---------------------------------------------------------------------------
// 4) ROLLING THE SQUARES (uses the same Markov chain, so the odds are true)
// ---------------------------------------------------------------------------

inline vector<square> rollStretch(int level, mt19937& rng) {
    vector<square> squares(wager::STRETCH_LENGTH, square::floor);
    uniform_real_distribution<double> roll(0.0, 1.0);
    square previous = square::floor;  // the starting checkpoint is safe
    for (int i = 0; i < wager::STRETCH_LENGTH - 1; ++i) {
        if (roll(rng) < transition(level, previous, square::mine)) {
            squares[i] = square::mine;
        }
        previous = squares[i];
    }
    // squares[STRETCH_LENGTH - 1] stays floor: the checkpoint never has a mine
    return squares;
}

// ---------------------------------------------------------------------------
// 5) RECURSION WITH TWO BRANCHES: walk or jump?
//
// best(i) = best chance to reach the checkpoint from safe position i
//   best(10) = 1                                       (base case: made it)
//   best(i)  = max( walk: land(i, i+1) * best(i+1),
//                   jump: land(i, i+2) * best(i+2) )   (jump only if i+2 <= 10)
//
// Every call makes up to 2 more calls, so the plain recursion grows like
// Fibonacci: T(n) = T(n-1) + T(n-2) + O(1)  ->  O(2^n) time  (really ~1.618^n).
// best(8), best(7), ... get recomputed again and again.
// With a DP table each position is solved once: O(n) time, O(n) space.
// ---------------------------------------------------------------------------

// chance of landing safely when going from position "from" to "to"
inline double land(int level, int from, int to) {
    if (to == wager::STRETCH_LENGTH) return 1.0;  // the checkpoint is always safe
    if (to - from == 1) return safeAfterWalk(level);
    return safeAfterJump(level);
}

// plain recursion, no table. "calls" counts how many times it runs. O(2^n)
inline double bestNaive(int level, int i, long long& calls) {
    calls++;
    if (i == wager::STRETCH_LENGTH) return 1.0;  // base case
    double walk = land(level, i, i + 1) * bestNaive(level, i + 1, calls);
    double jump = 0.0;
    if (i + 2 <= wager::STRETCH_LENGTH) {
        jump = land(level, i, i + 2) * bestNaive(level, i + 2, calls);
    }
    if (walk > jump) return walk;
    return jump;
}

// same recursion with a DP table (memo[i] = -1 means not computed). O(n)
inline double bestMemo(int level, int i, vector<double>& memo, long long& calls) {
    calls++;
    if (i == wager::STRETCH_LENGTH) return 1.0;  // base case
    if (memo[i] >= 0.0) return memo[i];          // DP: reuse the saved answer
    double walk = land(level, i, i + 1) * bestMemo(level, i + 1, memo, calls);
    double jump = 0.0;
    if (i + 2 <= wager::STRETCH_LENGTH) {
        jump = land(level, i, i + 2) * bestMemo(level, i + 2, memo, calls);
    }
    if (walk > jump) memo[i] = walk;
    else memo[i] = jump;
    return memo[i];
}

// best possible odds for a stretch if the player walks and jumps perfectly
inline double smartSurvival(int level) {
    if (level < 1) level = 1;
    vector<double> memo(wager::STRETCH_LENGTH + 1, -1.0);
    long long calls = 0;
    return bestMemo(level, 0, memo, calls);
}

// COUNTING: how many different walk/jump paths cross a stretch from i.
//   ways(10) = 1,  ways(9) = 1 (only a walk),  ways(i) = ways(i+1) + ways(i+2)
// That is the Fibonacci numbers: 89 paths for one 10-square stretch.
inline long long countPaths(int i) {
    if (i >= wager::STRETCH_LENGTH - 1) return 1;
    return countPaths(i + 1) + countPaths(i + 2);
}

// ---------------------------------------------------------------------------
// 6) STATISTICS
// ---------------------------------------------------------------------------

// money paid back at the checkpoint (before rounding down): wager*(1-edge)/odds
inline double payoutFor(double wagerAmount, double odds) {
    if (odds <= 0.0) return 0.0;
    return wagerAmount * (1.0 - wager::HOUSE_EDGE) / odds;
}

// expected profit of one bet:  E = odds*(payout - wager) + (1-odds)*(-wager)
// which simplifies to -edge * wager. With edge 0 the game is fair (E = 0).
inline double expectedProfit(double wagerAmount, double odds) {
    const double win = payoutFor(wagerAmount, odds) - wagerAmount;
    const double lose = -wagerAmount;
    return odds * win + (1.0 - odds) * lose;
}

// variance of the profit of one bet:  Var = E[X^2] - (E[X])^2
// (how spread out the results are; bigger = riskier)
inline double profitVariance(double wagerAmount, double odds) {
    const double win = payoutFor(wagerAmount, odds) - wagerAmount;
    const double lose = -wagerAmount;
    const double mean = expectedProfit(wagerAmount, odds);
    const double meanOfSquares = odds * win * win + (1.0 - odds) * lose * lose;
    return meanOfSquares - mean * mean;
}

// chance that square k (1..9) has a mine, following the Markov chain from the
// safe start. Recursive: m(0) = 0,  m(k) = m(k-1)*q + (1 - m(k-1))*p
inline double mineChanceAt(int level, int k) {
    if (k <= 0) return 0.0;  // the starting checkpoint is safe
    const double before = mineChanceAt(level, k - 1);
    return before * mineAfterMine(level) + (1.0 - before) * mineChance(level);
}

// expected number of mines in a stretch (linearity of expectation:
// add up each square's chance of being a mine)
inline double expectedMines(int level) {
    double total = 0.0;
    for (int k = 1; k <= wager::STRETCH_LENGTH - 1; ++k) {
        total += mineChanceAt(level, k);
    }
    return total;
}

// ---------------------------------------------------------------------------
// 7) THE RECURSION TREE FOR BRIDGES
//
// Draws every call the plain walk/jump recursion makes (left = walk,
// right = jump). Repeated positions show up many times, which is exactly
// the wasted work the DP table removes.
// ---------------------------------------------------------------------------

// adds the call for position i (and its children) and returns its index
inline int addCall(int level, int i, const vector<double>& memo, vector<treeNode>& nodes) {
    char text[64];
    if (i == wager::STRETCH_LENGTH) {
        snprintf(text, sizeof text, "best(%d) = 100%% checkpoint", i);
    } else {
        snprintf(text, sizeof text, "best(%d) = %.1f%%", i, memo[i] * 100.0);
    }
    treeNode node;
    node.label = text;
    nodes.push_back(node);
    const int me = static_cast<int>(nodes.size()) - 1;  // parent comes before its children

    if (i < wager::STRETCH_LENGTH) {
        const int walkChild = addCall(level, i + 1, memo, nodes);
        nodes[me].left = walkChild;
        if (i + 2 <= wager::STRETCH_LENGTH) {
            const int jumpChild = addCall(level, i + 2, memo, nodes);
            nodes[me].right = jumpChild;
        }
    }
    return me;
}

inline vector<treeNode> recursionTree(dpCache& table, int level) {
    if (level < 1) level = 1;
    survive(table, level, wager::STRETCH_LENGTH - 1);  // keep the DP table filled

    vector<double> memo(wager::STRETCH_LENGTH + 1, -1.0);
    long long calls = 0;
    bestMemo(level, 0, memo, calls);  // values for the labels

    vector<treeNode> nodes;
    addCall(level, 0, memo, nodes);
    return nodes;
}

}
