#pragma once
#include <cstdlib>
#include <string>

namespace config {

// reads the llm api key from the environment
inline std::string llmApiKey() {
    const char* k = std::getenv("ANTHROPIC_API_KEY");
    return k ? k : "";
}

// returns the llm host, which can be overridden for testing
inline std::string llmHost() {
    const char* h = std::getenv("LLM_HOST");
    return h ? h : "https://api.anthropic.com";
}
inline const char* LLM_PATH       = "/v1/messages";
inline const char* LLM_MODEL      = "claude-haiku-5-5";
inline const char* LLM_API_VERSION = "2023-06-01";

inline const int LLM_MAX_TOKENS        = 80;
inline const int LLM_TIMEOUT_SECONDS   = 3;
inline const int LLM_MAX_CALLS_PER_GAME = 100;
inline const int LLM_MIN_SECONDS_BETWEEN_CALLS = 3;
inline const int LLM_HISTORY_TURNS     = 3;

inline const double HOUSE_EDGE = 0.0;
inline const int    PORT       = 8080;

}

namespace wager {

using config::HOUSE_EDGE;

inline constexpr int       STRETCH_LENGTH      = 10;
inline constexpr long long START_MONEY         = 100;
inline constexpr long long MIN_WAGER           = 1;
inline constexpr double    MIN_SURVIVAL_PROB   = 0.01;
inline constexpr long long MAX_MONEY           = 1000000000000LL;
inline constexpr int       JUMP_WINDOW_MS      = 1000;
inline constexpr size_t    TOP_SCORES_SHOWN    = 10;
inline const char*         SCORES_FILE         = "scores.txt";

}
