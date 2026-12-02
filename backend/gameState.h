// gameState.h - everything the server remembers about one player's game
// (Part 1, header-only). Money is whole dollars everywhere; any decimal result
// is rounded down. The browser never sees the hidden mines.
#pragma once
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "config.h"
#include "probability.h"

using namespace std;

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

enum class gamePhase { wagering, playing, checkpoint, gameOver, exited };
enum class playerAction { forward, up, land };
enum class moveKind { none, walk, hop, jumpOver };
enum class outcomeKind { keepPlaying, checkpoint, died, gameOver };

// The result of one step.
struct stepOutcome {
    bool valid = true;
    string error;                 // why the step was refused (when valid is false)
    moveKind move = moveKind::none;
    bool exploded = false;
    outcomeKind outcome = outcomeKind::keepPlaying;
    long long reward = 0;              // paid at a checkpoint
};

// One point per finished stretch, for the BRIDGES line chart.
struct historyPoint {
    int level = 1;
    double probability = 0.0;
    long long money = 0;
};

struct scoreEntry {
    string initials;
    long long money = 0;
};

// ---------------------------------------------------------------------------
// Money and odds helpers
// ---------------------------------------------------------------------------

// Never lets the odds fall below the minimum (0.01).
inline double clampProbability(double p) {
    if (p < wager::MIN_SURVIVAL_PROB) return wager::MIN_SURVIVAL_PROB;
    if (p > 1.0) return 1.0;
    return p;
}

// wager x (1 - house edge) / odds, rounded down to a whole dollar.
// Never less than the wager.
inline long long computePayout(long long wagerAmount, double odds) {
    const double exact = wagerAmount * (1.0 - wager::HOUSE_EDGE) / clampProbability(odds);
    // The tiny 1e-9 stops 9.9999999 (a rounding error) from becoming 9.
    long long payout = static_cast<long long>(floor(exact + 1e-9));
    if (payout < wagerAmount) payout = wagerAmount;
    return payout;
}

// ---------------------------------------------------------------------------
// Text helpers (for the server replies)
// ---------------------------------------------------------------------------

inline string toString(gamePhase phase) {
    switch (phase) {
        case gamePhase::wagering:   return "wagering";
        case gamePhase::playing:    return "playing";
        case gamePhase::checkpoint: return "checkpoint";
        case gamePhase::gameOver:   return "gameover";
        case gamePhase::exited:     return "exited";
    }
    return "wagering";
}

inline string toString(probability::square square) {
    if (square == probability::square::mine) return "mine";
    return "floor";
}

inline string toString(moveKind move) {
    switch (move) {
        case moveKind::none:     return "none";
        case moveKind::walk:     return "walk";
        case moveKind::hop:      return "hop";
        case moveKind::jumpOver: return "jump";
    }
    return "none";
}

inline string toString(outcomeKind outcome) {
    switch (outcome) {
        case outcomeKind::keepPlaying:   return "continue";
        case outcomeKind::checkpoint: return "checkpoint";
        case outcomeKind::died:       return "died";
        case outcomeKind::gameOver:   return "gameover";
    }
    return "continue";
}

// Turns "forward", "up" or "land" into an action. Returns false for anything else.
inline bool actionFromString(const string& text, playerAction& action) {
    if (text == "forward") {
        action = playerAction::forward;
        return true;
    }
    if (text == "up") {
        action = playerAction::up;
        return true;
    }
    if (text == "land") {
        action = playerAction::land;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// High scores: a text file with one "INITIALS dollars" line per score
// ---------------------------------------------------------------------------

// Letters only, upper case, 3 characters maximum, "AAA" if empty.
inline string sanitizeInitials(const string& text) {
    string out;
    for (char c : text) {
        const unsigned char letter = static_cast<unsigned char>(c);
        if (letter < 128 && isalpha(letter) && out.size() < 3) {
            out += static_cast<char>(toupper(letter));
        }
    }
    if (out.empty()) out = "AAA";
    return out;
}

// The SCORES_FILE environment variable, or the file named in config.h.
inline string scoresFilePath() {
    const char* path = getenv("SCORES_FILE");
    if (path != nullptr && *path != '\0') return path;
    return wager::SCORES_FILE;
}

// One lock for the scores file, so two players finishing at once do not clash.
inline mutex& scoresMutex() {
    static mutex m;
    return m;
}

inline void saveScore(const string& initials, long long money) {
    lock_guard<mutex> lock(scoresMutex());
    ofstream file(scoresFilePath(), ios::app);
    if (file) {
        file << initials << ' ' << money << '\n';
    } else {
        cerr << "Could not write " << scoresFilePath() << "\n";
    }
}

// Reads the file, sorts highest first, and returns the top n.
inline vector<scoreEntry> topScores(size_t n) {
    vector<scoreEntry> scores;
    {
        lock_guard<mutex> lock(scoresMutex());
        ifstream file(scoresFilePath());
        string line;
        while (getline(file, line)) {
            istringstream parts(line);
            scoreEntry entry;
            if (parts >> entry.initials >> entry.money) {
                scores.push_back(entry);
            }
        }
    }
    stable_sort(scores.begin(), scores.end(), [](const scoreEntry& a, const scoreEntry& b) {
        return a.money > b.money;
    });
    if (scores.size() > n) scores.resize(n);
    return scores;
}

// ---------------------------------------------------------------------------
// One player's game
// ---------------------------------------------------------------------------

class gameState {
public:
    string initials = "AAA";
    long long money = wager::START_MONEY;
    long long wagerAmount = 0;          // the current wager
    int level = 1;
    int position = 0;                   // squares from the start of the course
    int checkpointPosition = 0;         // position of the last checkpoint
    gamePhase phase = gamePhase::wagering;
    double odds = 0.0;                  // survival odds of the next stretch
    long long finalScore = 0;
    vector<historyPoint> history;
    probability::dpCache dp;            // this game's DP table (for the odds and BRIDGES)

    // Facts for the LLM
    int deaths = 0;
    int checkpointsReached = 0;
    bool justDied = false;              // true from a death until the next wager (exit is allowed then)
    long long lastWager = 0;
    double lastOdds = 0.0;
    bool lastWon = false;
    long long lastProfit = 0;

    gameState() {
        random_device device;
        rng.seed(device());
    }

    // Fixed seed, for repeatable testing only.
    void seedRandom(unsigned seed) {
        rng.seed(seed);
    }

    // ---- Game lifecycle ----

    void startGame(const string& name) {
        initials = sanitizeInitials(name);
        money = wager::START_MONEY;
        level = 1;
        position = 0;
        checkpointPosition = 0;
        finalScore = 0;
        history.clear();
        dp.clear();
        squares.clear();
        deaths = 0;
        checkpointsReached = 0;
        justDied = false;
        lastWager = 0;
        lastOdds = 0.0;
        lastWon = false;
        lastProfit = 0;
        beginWagerPhase();
    }

    void beginWagerPhase() {
        phase = gamePhase::wagering;
        wagerAmount = 0;
        upPressed = false;
        odds = clampProbability(probability::stretchSurvival(dp, level));
    }

    // Returns "" if the wager is accepted, otherwise the reason it was refused.
    string placeWager(long long amount) {
        if (phase != gamePhase::wagering && phase != gamePhase::checkpoint) {
            return "You can only wager at the start or at a checkpoint.";
        }
        if (amount < wager::MIN_WAGER) {
            return "The minimum wager is $1.";
        }
        if (amount > money) {
            return "You cannot wager more money than you have.";
        }
        money = money - amount;
        wagerAmount = amount;
        justDied = false;
        squares = probability::rollStretch(level, rng);
        upPressed = false;
        phase = gamePhase::playing;
        return "";
    }

    // ---- Playing ----

    stepOutcome step(playerAction action) {
        stepOutcome result;
        if (phase != gamePhase::playing) {
            result.valid = false;
            result.error = "No stretch in progress. Place a wager first.";
            return result;
        }

        // Up: open the jump window. Nothing moves and nothing is revealed.
        if (action == playerAction::up) {
            upPressed = true;
            jumpEnds = steadyClock::now() + chrono::milliseconds(wager::JUMP_WINDOW_MS);
            result.move = moveKind::hop;
            return result;
        }

        // Land: the browser shows the player back on the ground, so the jump
        // window closes now. A Forward after this walks, matching the screen.
        if (action == playerAction::land) {
            upPressed = false;
            result.move = moveKind::none;
            return result;
        }

        // Forward: jump over one square if Up was just pressed, otherwise walk.
        // From the last square before the checkpoint the player walks instead,
        // so the checkpoint is never jumped over.
        int distance = 1;
        result.move = moveKind::walk;
        if (jumpActive() && stretchIndex() < wager::STRETCH_LENGTH - 1) {
            distance = 2;
            result.move = moveKind::jumpOver;
        }
        upPressed = false;

        const int landing = stretchIndex() + distance;   // 1 to 10 inside the stretch
        const int squareIndex = landing - 1;             // index into squares (0 to 9)

        // Only the landing square counts: a jumped-over mine does nothing.
        if (squareIndex < static_cast<int>(squares.size()) &&
            squares[squareIndex] == probability::square::mine) {
            result.exploded = true;
            die();
            if (isGameOver()) {
                result.outcome = outcomeKind::gameOver;
            } else {
                result.outcome = outcomeKind::died;
            }
            return result;
        }

        position = position + distance;
        if (landing == wager::STRETCH_LENGTH) {
            result.reward = reachCheckpoint();
            result.outcome = outcomeKind::checkpoint;
        }
        return result;
    }

    // Position within the current stretch (0 = standing on the last checkpoint).
    int stretchIndex() const {
        return position - checkpointPosition;
    }

    // True if Up was pressed and its window has not run out.
    bool jumpActive() const {
        return upPressed && steadyClock::now() < jumpEnds;
    }


    // Pays the reward and gets the next stretch ready. Returns the reward.
    long long reachCheckpoint() {
        const long long reward = computePayout(wagerAmount, odds);
        money = money + reward;
        if (money > wager::MAX_MONEY) money = wager::MAX_MONEY;

        lastWager = wagerAmount;
        lastOdds = odds;
        lastWon = true;
        lastProfit = reward - wagerAmount;
        checkpointsReached++;
        justDied = false;

        checkpointPosition = position;
        level++;
        phase = gamePhase::checkpoint;
        wagerAmount = 0;
        upPressed = false;
        squares.clear();
        odds = clampProbability(probability::stretchSurvival(dp, level));
        recordHistory();
        return reward;
    }

    // The wager was already taken out of the money, so it is simply lost.
    void die() {
        lastWager = wagerAmount;
        lastOdds = odds;
        lastWon = false;
        lastProfit = -wagerAmount;
        deaths++;

        position = checkpointPosition;
        squares.clear();
        recordHistory();
        if (isGameOver()) {
            phase = gamePhase::gameOver;
            wagerAmount = 0;
            justDied = false;
        } else {
            beginWagerPhase();   // same level, new wager
            justDied = true;     // the player may cash out instead of wagering again
        }
    }

    // Exit is allowed at a checkpoint, or right after a death while the
    // player still has at least the minimum wager.
    bool canExit() const {
        if (phase == gamePhase::checkpoint) return true;
        return phase == gamePhase::wagering && justDied && money >= wager::MIN_WAGER;
    }

    // Returns "" if the player left, otherwise the reason they cannot.
    string exitGame() {
        if (!canExit()) {
            return "You can only exit at a checkpoint or right after a death.";
        }
        finalScore = money;
        phase = gamePhase::exited;
        return "";
    }

    // True if the player cannot afford the minimum wager.
    bool isGameOver() const {
        return money < wager::MIN_WAGER;
    }

    void recordHistory() {
        historyPoint point;
        point.level = level;
        point.probability = odds;
        point.money = money;
        history.push_back(point);
    }

private:
    using steadyClock = chrono::steady_clock;

    vector<probability::square> squares;   // the 10 hidden squares (server only)
    bool upPressed = false;
    steadyClock::time_point jumpEnds{};
    mt19937 rng;
};