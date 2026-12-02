#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "config.h"
#include "httplib.h"
#include "json.hpp"

inline constexpr const char* LLM_SYSTEM_PROMPT = R"(You are HOUSE, the deadpan AI that runs a platformer gambling game.
Your goal is to persuade the player to keep playing and keep wagering.
Personality: dry, robotic, quietly funny; you speak like a system readout
but clearly want the player to stay.

Rules:
- Reply in 1-2 short sentences, under 30 words. Plain text only.
- You may quote the odds and balance you are given, but never invent or
  change numbers.
- React to the event you are given (before_wager, after_death, checkpoint,
  player_ahead, trying_to_exit).
- Don't repeat lines you've already said in this conversation.
- If the player is trying to exit, make one attempt to change their mind;
  do not threaten or guilt-trip.)";

enum class LlmEvent { BeforeWager, AfterDeath, Checkpoint, PlayerAhead, TryingToExit };

struct LlmContext {
    LlmEvent event;
    long   balanceCents    = 0;
    long   startCents      = 10000;
    long   lastWagerCents  = 0;
    double lastOdds        = 0.0;
    bool   lastWon         = false;
    long   lastProfitCents = 0;
    double nextOdds        = 0.0;
    int    deaths          = 0;
    int    checkpoints     = 0;
};

class LlmClient {
public:
    // starts a background llm request, or queues a canned line
    void requestLine(const std::string& sessionId, const LlmContext& ctx) {
        std::lock_guard<std::mutex> lk(mu_);
        Session& s = sessions_[sessionId];
        auto now = Clock::now();

        bool busy       = s.pending != nullptr;
        bool tooSoon    = s.callsUsed > 0 &&
                          now - s.lastCall < std::chrono::seconds(config::LLM_MIN_SECONDS_BETWEEN_CALLS);
        bool outOfCalls = s.callsUsed >= config::LLM_MAX_CALLS_PER_GAME;
        bool noKey      = config::llmApiKey().empty();

        if (busy) return;
        if (tooSoon || outOfCalls || noKey) {
            s.ready = fallback(ctx.event);
            return;
        }

        s.pending = std::make_shared<PendingCall>();
        s.pendingUserMsg = buildUserMessage(ctx);
        s.pendingEvent = ctx.event;
        s.started = s.lastCall = now;
        s.callsUsed++;
        s.ready.clear();

        std::thread(callApi, s.pending, s.history, s.pendingUserMsg).detach();
    }

    // returns the llm line, a canned line, or "" while waiting
    std::string pollLine(const std::string& sessionId) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = sessions_.find(sessionId);
        if (it == sessions_.end()) return "";
        Session& s = it->second;

        if (s.pending) {
            bool done, ok;
            std::string text;
            {
                std::lock_guard<std::mutex> plk(s.pending->mu);
                done = s.pending->done;
                ok   = s.pending->ok;
                text = s.pending->text;
            }
            bool timedOut = Clock::now() - s.started >
                            std::chrono::seconds(config::LLM_TIMEOUT_SECONDS + 1);
            if (!done && !timedOut) return "";

            if (done && ok) {
                s.history.emplace_back(s.pendingUserMsg, text);
                while ((int)s.history.size() > config::LLM_HISTORY_TURNS) s.history.pop_front();
                s.ready = text;
            } else {
                s.ready = fallback(s.pendingEvent);
            }
            s.pending.reset();
        }

        std::string line = std::move(s.ready);
        s.ready.clear();
        return line;
    }

    // forgets a session
    void endSession(const std::string& sessionId) {
        std::lock_guard<std::mutex> lk(mu_);
        sessions_.erase(sessionId);
    }

    // builds the prompt from the game facts
    static std::string buildUserMessage(const LlmContext& c) {
        std::string m;
        m += "Event: " + std::string(eventName(c.event)) + "\n";
        m += "Balance: " + dollars(c.balanceCents) +
             " (started at " + dollars(c.startCents) + ")\n";
        if (c.lastWagerCents > 0) {
            m += "Last wager: " + dollars(c.lastWagerCents) + " at " +
                 percent(c.lastOdds) + " survival odds, " +
                 (c.lastWon ? "won " + dollars(c.lastProfitCents) : std::string("lost it")) +
                 "\n";
        }
        if (c.nextOdds > 0) m += "Next stretch survival odds: " + percent(c.nextOdds) + "\n";
        m += "Deaths so far: " + std::to_string(c.deaths) + "\n";
        m += "Checkpoints reached: " + std::to_string(c.checkpoints);
        return m;
    }

    // returns a random canned line for the event
    static std::string fallback(LlmEvent e) {
        static const std::unordered_map<int, std::vector<std::string>> lines = {
            {(int)LlmEvent::BeforeWager,
             {"Wager input requested. The floor is waiting.",
              "Odds displayed above. The house recommends optimism.",
              "Every square looks safe. That is the fun part."}},
            {(int)LlmEvent::AfterDeath,
             {"Mine detonated. Wager forfeited. Floor repairs complete.",
              "Setback logged. The next stretch has been freshly rolled.",
              "Explosion recorded. Your balance survived. Shall we continue?"}},
            {(int)LlmEvent::Checkpoint,
             {"Checkpoint reached. No detonations recorded. Impressive.",
              "Survival confirmed. Shall we test it again?",
              "Payout delivered. The next ten squares are standing by."}},
            {(int)LlmEvent::PlayerAhead,
             {"Balance above starting value. Quitting while ahead is a common human error.",
              "You are winning. The house finds this acceptable. Continue.",
              "Profit detected. Statistically, the streak is still going."}},
            {(int)LlmEvent::TryingToExit,
             {"Exit request received. Processing reluctance... complete. Are you sure?",
              "Leaving now means never knowing what the next stretch held.",
              "Cashing out logged as an option. Continuing is also an option."}},
        };
        static std::mt19937 rng{std::random_device{}()};
        static std::mutex rngMu;
        const auto& v = lines.at((int)e);
        std::lock_guard<std::mutex> lk(rngMu);
        return v[std::uniform_int_distribution<size_t>(0, v.size() - 1)(rng)];
    }

private:
    using Clock = std::chrono::steady_clock;
    using json  = nlohmann::json;
    using History = std::deque<std::pair<std::string, std::string>>;

    struct PendingCall {
        std::mutex mu;
        bool done = false;
        bool ok = false;
        std::string text;
    };

    struct Session {
        History history;
        std::shared_ptr<PendingCall> pending;
        std::string pendingUserMsg;
        LlmEvent pendingEvent = LlmEvent::Checkpoint;
        Clock::time_point started{};
        Clock::time_point lastCall{};
        std::string ready;
        int callsUsed = 0;
    };

    // calls the llm api on a background thread
    static void callApi(std::shared_ptr<PendingCall> out, History history, std::string userMsg) {
        bool ok = false;
        std::string text;
        try {
            json messages = json::array();
            for (auto& [u, a] : history) {
                messages.push_back({{"role", "user"}, {"content", u}});
                messages.push_back({{"role", "assistant"}, {"content", a}});
            }
            messages.push_back({{"role", "user"}, {"content", userMsg}});

            json body = {
                {"model", config::LLM_MODEL},
                {"max_tokens", config::LLM_MAX_TOKENS},
                {"system", LLM_SYSTEM_PROMPT},
                {"messages", messages},
            };

            httplib::Client cli(config::llmHost());
            cli.set_connection_timeout(config::LLM_TIMEOUT_SECONDS, 0);
            cli.set_read_timeout(config::LLM_TIMEOUT_SECONDS, 0);
            httplib::Headers headers = {
                {"x-api-key", config::llmApiKey()},
                {"anthropic-version", config::LLM_API_VERSION},
            };

            auto res = cli.Post(config::LLM_PATH, headers, body.dump(), "application/json");
            if (res && res->status == 200) {
                json reply = json::parse(res->body);
                for (auto& block : reply.at("content"))
                    if (block.value("type", "") == "text") text += block.value("text", "");
                text = sanitize(text);
                ok = !text.empty();
            }
        } catch (...) {
            ok = false;
        }
        std::lock_guard<std::mutex> lk(out->mu);
        out->ok = ok;
        out->text = text;
        out->done = true;
    }

    // trims and shortens the reply
    static std::string sanitize(std::string s) {
        for (char& ch : s)
            if (ch == '\n' || ch == '\r') ch = ' ';
        auto trimmable = [](char ch) { return ch == ' ' || ch == '"'; };
        while (!s.empty() && trimmable(s.front())) s.erase(s.begin());
        while (!s.empty() && trimmable(s.back())) s.pop_back();
        if (s.size() > 200) s = s.substr(0, 197) + "...";
        return s;
    }

    static const char* eventName(LlmEvent e) {
        switch (e) {
            case LlmEvent::BeforeWager:  return "before_wager";
            case LlmEvent::AfterDeath:   return "after_death";
            case LlmEvent::Checkpoint:   return "checkpoint";
            case LlmEvent::PlayerAhead:  return "player_ahead";
            case LlmEvent::TryingToExit: return "trying_to_exit";
        }
        return "checkpoint";
    }

    static std::string dollars(long cents) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%s$%ld.%02ld", cents < 0 ? "-" : "",
                      std::labs(cents) / 100, std::labs(cents) % 100);
        return buf;
    }

    static std::string percent(double p) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%.0f%%", p * 100.0);
        return buf;
    }

    std::unordered_map<std::string, Session> sessions_;
    std::mutex mu_;
};
