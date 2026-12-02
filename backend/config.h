// config.h — settings for the backend (LLM portion shown here)
#pragma once
#include <cstdlib>
#include <string>

namespace config {

// ---- LLM -----------------------------------------------------------------
// API key comes from an environment variable (set it as a Codespaces secret),
// so it is never committed to Git or sent to the browser.
inline std::string llmApiKey() {
    const char* k = std::getenv("ANTHROPIC_API_KEY");
    return k ? k : "";
}

// Host and path of the LLM API. LLM_HOST can be overridden (e.g. a local
// mock server "http://localhost:8099") for testing without an API key.
inline std::string llmHost() {
    const char* h = std::getenv("LLM_HOST");
    return h ? h : "https://api.anthropic.com";
}
inline const char* LLM_PATH       = "/v1/messages";
inline const char* LLM_MODEL      = "claude-haiku-5-5";   // check provider docs
inline const char* LLM_API_VERSION = "2023-06-01";

inline const int LLM_MAX_TOKENS        = 80;   // 1-2 sentences
inline const int LLM_TIMEOUT_SECONDS   = 3;    // after this, use a fallback
inline const int LLM_MAX_CALLS_PER_GAME = 100;
inline const int LLM_MIN_SECONDS_BETWEEN_CALLS = 3;
inline const int LLM_HISTORY_TURNS     = 3;    // remembered exchanges

// ---- Game ----------------------------------------------------------------
inline const double HOUSE_EDGE = 0.0;   // 0 = fair payout
inline const int    PORT       = 8080;

}  // namespace config

// ---- Game rules (used by probability.h and gameState.h) --------------------
namespace wager {

using config::HOUSE_EDGE;                              // 0 = fair payout

inline constexpr int       STRETCH_LENGTH      = 10;       // squares between checkpoints
// Money is whole dollars everywhere (no cents); any decimal result is rounded down.
inline constexpr long long START_MONEY         = 100;      // $100
inline constexpr long long MIN_WAGER           = 1;        // $1
inline constexpr double    MIN_SURVIVAL_PROB   = 0.01;     // keeps the payout from exploding
inline constexpr long long MAX_MONEY           = 1000000000000LL;   // $1 trillion: stops overflow and keeps the
                                                                    // number exact in the browser (JavaScript)
inline constexpr int       JUMP_WINDOW_MS      = 1000;     // Forward within this time after Up jumps over a square
                                                           // (keep above JUMP_AIR_MS in game.js, plus network delay)
inline constexpr size_t    TOP_SCORES_SHOWN    = 10;
inline const char*         SCORES_FILE         = "scores.txt";   // "INITIALS dollars" per line

}  // namespace wager