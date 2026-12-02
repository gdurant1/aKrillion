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

enum class gamePhase { wagering, playing, checkpoint, gameOver, exited };
enum class playerAction { forward, up, land };
enum class moveKind { none, walk, hop, jumpOver };
enum class outcomeKind { keepPlaying, checkpoint, died, gameOver };

struct stepOutcome {
    bool valid = true;
    string error;
    moveKind move = moveKind::none;
    bool exploded = false;
    outcomeKind outcome = outcomeKind::keepPlaying;
    long long reward = 0;
};

struct historyPoint {
    int level = 1;
    double probability = 0.0;
    long long money = 0;
};

struct scoreEntry {
    string initials;
    long long money = 0;
};

// keeps the odds between the minimum and 1
inline double clampProbability(double p) {
    if (p < wager::MIN_SURVIVAL_PROB) return wager::MIN_SURVIVAL_PROB;
    if (p > 1.0) return 1.0;
    return p;
}

// pays wager / odds, rounded down, never less than the wager
inline long long computePayout(long long wagerAmount, double odds) {
    const double exact = wagerAmount * (1.0 - wager::HOUSE_EDGE) / clampProbability(odds);
    long long payout = static_cast<long long>(floor(exact + 1e-9));
    if (payout < wagerAmount) payout = wagerAmount;
    return payout;
}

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

// turns forward, up or land into an action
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

// keeps up to 3 letters, upper-cased, or aaa if empty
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

// returns the high score file path
inline string scoresFilePath() {
    const char* path = getenv("SCORES_FILE");
    if (path != nullptr && *path != '\0') return path;
    return wager::SCORES_FILE;
}

// lock for the score file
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

// returns the top n scores, highest first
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

class gameState {
public:
    string initials = "AAA";
    long long money = wager::START_MONEY;
    long long wagerAmount = 0;
    int level = 1;
    int position = 0;
    int checkpointPosition = 0;
    gamePhase phase = gamePhase::wagering;
    double odds = 0.0;
    long long finalScore = 0;
    vector<historyPoint> history;
    probability::dpCache dp;

    int deaths = 0;
    int checkpointsReached = 0;
    bool justDied = false;
    long long lastWager = 0;
    double lastOdds = 0.0;
    bool lastWon = false;
    long long lastProfit = 0;

    gameState() {
        random_device device;
        rng.seed(device());
    }

    // fixed seed for testing
    void seedRandom(unsigned seed) {
        rng.seed(seed);
    }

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

    // takes the wager and rolls the stretch; returns an error or ""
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

    stepOutcome step(playerAction action) {
        stepOutcome result;
        if (phase != gamePhase::playing) {
            result.valid = false;
            result.error = "No stretch in progress. Place a wager first.";
            return result;
        }

        if (action == playerAction::up) {
            upPressed = true;
            jumpEnds = steadyClock::now() + chrono::milliseconds(wager::JUMP_WINDOW_MS);
            result.move = moveKind::hop;
            return result;
        }

        if (action == playerAction::land) {
            upPressed = false;
            result.move = moveKind::none;
            return result;
        }

        int distance = 1;
        result.move = moveKind::walk;
        if (jumpActive() && stretchIndex() < wager::STRETCH_LENGTH - 1) {
            distance = 2;
            result.move = moveKind::jumpOver;
        }
        upPressed = false;

        const int landing = stretchIndex() + distance;
        const int squareIndex = landing - 1;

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

    // position inside the current stretch
    int stretchIndex() const {
        return position - checkpointPosition;
    }

    // true if up was pressed and the window is still open
    bool jumpActive() const {
        return upPressed && steadyClock::now() < jumpEnds;
    }

    // pays the reward, moves to the next level, returns the reward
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

    // loses the wager and respawns at the checkpoint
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
            beginWagerPhase();
            justDied = true;
        }
    }

    // true at a checkpoint, or right after a death with money left
    bool canExit() const {
        if (phase == gamePhase::checkpoint) return true;
        return phase == gamePhase::wagering && justDied && money >= wager::MIN_WAGER;
    }

    // ends the game; returns an error or ""
    string exitGame() {
        if (!canExit()) {
            return "You can only exit at a checkpoint or right after a death.";
        }
        finalScore = money;
        phase = gamePhase::exited;
        return "";
    }

    // true if the player cannot afford the minimum wager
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

    vector<probability::square> squares;
    bool upPressed = false;
    steadyClock::time_point jumpEnds{};
    mt19937 rng;
};
