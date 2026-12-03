// probability_test.cpp: checks probability.h by simulation (Monte Carlo)
// Build and run from backend/:
//   g++ -std=c++17 -O2 probability_test.cpp -o probability_test && ./probability_test
#include <cstdio>
#include <random>
#include <vector>

#include "probability.h"

using namespace std;
using namespace probability;

int main() {
    mt19937 rng(12345);
    dpCache dp;
    const int trials = 200000;

    printf("level | walk odds: math  sim   | smart odds: math  sim   | mines: math  sim\n");
    for (int level = 1; level <= 26; level += 5) {
        const double walkMath = stretchSurvival(dp, level);
        const double smartMath = smartSurvival(level);
        const double minesMath = expectedMines(level);

        int walkWins = 0, jumpWins = 0;
        long long mineCount = 0;
        for (int t = 0; t < trials; ++t) {
            vector<square> s = rollStretch(level, rng);
            // walker lands on every square 1..9
            bool alive = true;
            for (int k = 1; k <= wager::STRETCH_LENGTH - 1; ++k) {
                if (s[k - 1] == square::mine) alive = false;
                if (s[k - 1] == square::mine) mineCount++;
            }
            if (alive) walkWins++;
            // jumper lands on 2, 4, 6, 8, 10
            alive = true;
            for (int k = 2; k <= wager::STRETCH_LENGTH; k += 2) {
                if (s[k - 1] == square::mine) alive = false;
            }
            if (alive) jumpWins++;
        }
        printf("%5d |        %5.1f%% %5.1f%% |         %5.1f%% %5.1f%% |      %.3f %.3f\n",
               level, walkMath * 100, 100.0 * walkWins / trials,
               smartMath * 100, 100.0 * jumpWins / trials,
               minesMath, double(mineCount) / trials);
    }

    // recursion: plain vs DP call counts
    long long naiveCalls = 0, memoCalls = 0;
    vector<double> memo(wager::STRETCH_LENGTH + 1, -1.0);
    double a = bestNaive(1, 0, naiveCalls);
    double b = bestMemo(1, 0, memo, memoCalls);
    printf("\nwalk/jump recursion, level 1: plain = %.4f in %lld calls, DP = %.4f in %lld calls\n",
           a, naiveCalls, b, memoCalls);
    printf("paths across one stretch: %lld\n", countPaths(0));
    printf("recursion tree nodes for BRIDGES: %zu\n", recursionTree(dp, 1).size());

    // statistics: one $100 bet at level 1, checked by simulation
    const double odds = stretchSurvival(dp, 1);
    double total = 0, totalSq = 0;
    uniform_real_distribution<double> roll(0.0, 1.0);
    for (int t = 0; t < trials; ++t) {
        double profit = (roll(rng) < odds) ? payoutFor(100, odds) - 100 : -100;
        total += profit;
        totalSq += profit * profit;
    }
    const double simMean = total / trials;
    printf("\n$100 bet at level 1: expected profit math %.2f sim %.2f | variance math %.1f sim %.1f\n",
           expectedProfit(100, odds), simMean, profitVariance(100, odds),
           totalSq / trials - simMean * simMean);
    return 0;
}
