// main.cpp - HTTP server and routes for the Wager Platformer.
//
// One program serves everything: the JSON routes below AND the frontend files
// (index.html, style.css, game.js, api.js). Because the page and the routes
// share one address, the browser needs no CORS setup and api.js can leave
// SERVER_URL empty. This is the simplest setup for a GitHub Codespace.
//
// ----------------------------------------------------------------------------
// BUILD (from the backend/ folder; needs libssl-dev and libcurl4-openssl-dev)
//   g++ -std=c++17 -O2 -pthread -DCPPHTTPLIB_OPENSSL_SUPPORT -I/path/to/bridges/include
//       main.cpp -o wager_server -lssl -lcrypto -lcurl      (one command, one line)
// While BRIDGES is not installed yet, add -DWAGER_NO_BRIDGES and drop the
// BRIDGES include and -lcurl; everything else still works.
//
// RUN
//   ANTHROPIC_API_KEY=...  BRIDGES_USER_ID=...  BRIDGES_API_KEY=...  ./wager_server
// In a Codespace, set these as Codespaces secrets instead. All three are
// optional: without an LLM key the HOUSE character uses its canned lines, and
// without BRIDGES credentials the visualization is skipped.
//
// OPTIONAL ENVIRONMENT VARIABLES
//   PORT          port to listen on (default config::PORT)
//   FRONTEND_DIR  folder holding index.html (default: found automatically)
//   SCORES_FILE   high score file (default scores.txt in the current folder)
//   WAGER_SEED    fixed random seed, for repeatable testing only
// ----------------------------------------------------------------------------
//
// PART 1 INTERFACE USED BY THIS FILE
// main.cpp only touches game rules through the names below. If the real
// probability.h / game_state.h differ, change them here, in one place.
//
//   probability.h  (namespace probability)
//     enum class Square { Floor, Block, Pit }
//     double stretchSurvival(int startPosition)         survival odds, 0..1, already >= the minimum
//     std::vector<Square> rollStretch(int startPosition, std::mt19937& rng)   the 10 hidden squares
//     std::vector<std::vector<double>> dpTable()        cached DP values, for BRIDGES
//     std::vector<TreeNode> recursionTree(int startPosition)   {label, left, right}, for BRIDGES
//
//   game_state.h
//     struct GameState: balanceCents, wagerCents, position, stretchStart, stretchOdds,
//        walking, gameOver, deaths, checkpointsReached, lastWagerCents, lastOdds,
//        lastWon, lastProfitCents, stretchNumber, survivalHistory, moneyHistory
//     enum class Action { Forward, Up };   enum class StepResult { Moved, Blocked, Jumped, Died };
//     struct StepOutcome { StepResult result; long rewardCents; bool reachedCheckpoint; int squareIndex; }
//     const char* checkWager(const GameState&, long long cents)    nullptr = allowed, else the reason
//     void placeWager(GameState&, long cents, double odds, std::vector<Square> squares)
//     StepOutcome step(GameState&, Action)
//     long payoutCents(long wagerCents, double odds)
//     bool atCheckpoint(const GameState&)
//     constants START_CENTS, CHECKPOINT_EVERY

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "config.h"
#include "third_party/httplib.h"
#include "third_party/json.hpp"

#include "llm_client.h"
#include "probability.h"
#include "game_state.h"

// BRIDGES is large, so it is included here and only here. The teammate's file
// is named bridgesView.h while the README says bridges_view.h; accept either.
#ifndef WAGER_NO_BRIDGES
#  if __has_include("bridgesView.h")
#    include "bridgesView.h"
#  else
#    include "bridges_view.h"
#  endif
#endif

namespace {

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

constexpr std::size_t MAX_SESSIONS = 500;
constexpr auto SESSION_IDLE_LIMIT = std::chrono::hours(2);
constexpr int BRIDGES_WAIT_SECONDS = 10;     // how long a response waits for the BRIDGES upload
constexpr std::size_t TOP_SCORES = 10;
constexpr std::size_t MAX_BODY_BYTES = 4096;

LlmClient g_llm;


// Random numbers (one generator for the whole server, guarded by a mutex)


std::mutex g_rngMutex;

std::mt19937& rng() {
    static std::mt19937 generator = [] {
        const char* seed = std::getenv("WAGER_SEED");
        if (seed != nullptr && *seed != '\0') {
            return std::mt19937(static_cast<unsigned>(std::strtoul(seed, nullptr, 10)));
        }
        std::random_device device;
        return std::mt19937(device());
    }();
    return generator;
}

// 32 hex characters from the operating system's random source.
std::string newSessionId() {
    std::random_device device;
    char text[40];
    std::snprintf(text, sizeof text, "%08x%08x%08x%08x", device(), device(), device(), device());
    return text;
}


// Sessions: one per player


struct Session {
    std::mutex mu;                 // held while a route reads or changes this game
    std::string initials;
    GameState game;
    int lastStretchStart = 0;      // which stretch the recursion tree should show
    Clock::time_point lastUsed = Clock::now();
};

class SessionStore {
public:
    // Returns null when the server is full.
    std::pair<std::string, std::shared_ptr<Session>> create() {
        std::lock_guard<std::mutex> lock(mu_);
        if (sessions_.size() >= MAX_SESSIONS) dropIdle();
        if (sessions_.size() >= MAX_SESSIONS) return {"", nullptr};
        std::string id = newSessionId();
        auto session = std::make_shared<Session>();
        sessions_[id] = session;
        return {id, session};
    }

    std::shared_ptr<Session> find(const std::string& id) {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) return nullptr;
        it->second->lastUsed = Clock::now();
        return it->second;
    }

    void remove(const std::string& id) {
        std::lock_guard<std::mutex> lock(mu_);
        sessions_.erase(id);
    }

private:
    void dropIdle() {
        const auto now = Clock::now();
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            if (now - it->second->lastUsed > SESSION_IDLE_LIMIT) {
                g_llm.endSession(it->first);
                it = sessions_.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::mutex mu_;
    std::unordered_map<std::string, std::shared_ptr<Session>> sessions_;
};

SessionStore g_sessions;


// High scores: a plain text file, one "INITIALS cents" line per score


struct Score {
    std::string initials;
    long long scoreCents = 0;
};

class ScoreBoard {
public:
    explicit ScoreBoard(std::string path) : path_(std::move(path)) {}

    void add(const std::string& initials, long long cents) {
        std::lock_guard<std::mutex> lock(mu_);
        std::ofstream file(path_, std::ios::app);
        if (file) file << initials << ' ' << cents << '\n';
        else std::cerr << "Could not write " << path_ << "\n";
    }

    std::vector<Score> top(std::size_t count) {
        std::vector<Score> scores;
        {
            std::lock_guard<std::mutex> lock(mu_);
            std::ifstream file(path_);
            std::string line;
            while (std::getline(file, line)) {
                std::istringstream parts(line);
                Score score;
                if (parts >> score.initials >> score.scoreCents) scores.push_back(score);
            }
        }
        std::stable_sort(scores.begin(), scores.end(),
                         [](const Score& a, const Score& b) { return a.scoreCents > b.scoreCents; });
        if (scores.size() > count) scores.resize(count);
        return scores;
    }

private:
    std::string path_;
    std::mutex mu_;
};

std::unique_ptr<ScoreBoard> g_scores;

json scoresToJson(const std::vector<Score>& scores) {
    json list = json::array();
    for (const Score& s : scores) list.push_back({{"initials", s.initials}, {"scoreCents", s.scoreCents}});
    return list;
}

// BRIDGES (runs once, when the game ends)

#ifndef WAGER_NO_BRIDGES

// Call with the session locked: copies everything BRIDGES needs.
bridges_view::GameData buildBridgesData(const Session& s) {
    bridges_view::GameData data;
    data.dpTable = probability::dpTable();
    for (const probability::TreeNode& n : probability::recursionTree(s.lastStretchStart)) {
        bridges_view::RecursionNode node;
        node.label = n.label;
        node.left = n.left;
        node.right = n.right;
        data.recursionTree.push_back(node);
    }
    data.stretchNumber = s.game.stretchNumber;
    data.survivalProbability = s.game.survivalHistory;
    data.moneyCents = s.game.moneyHistory;
    return data;
}

// Uploads on a separate thread and waits a few seconds for the links. If the
// upload is slow the response goes out without them and the thread finishes
// on its own. Never throws; failures come back in "error".
json runBridges(bridges_view::GameData data) {
    auto promise = std::make_shared<std::promise<bridges_view::Links>>();
    std::future<bridges_view::Links> future = promise->get_future();
    std::thread([promise, data]() {
        try {
            promise->set_value(bridges_view::visualizeGame(data));
        } catch (...) {
            bridges_view::Links failed;
            failed.error = "BRIDGES upload failed.";
            promise->set_value(failed);
        }
    }).detach();

    if (future.wait_for(std::chrono::seconds(BRIDGES_WAIT_SECONDS)) != std::future_status::ready) {
        return json::object({{"dpTable", ""}, {"recursionTree", ""}, {"lineChart", ""},
                             {"error", "The BRIDGES upload is taking too long."}});
    }
    const bridges_view::Links links = future.get();
    json out = {{"dpTable", links.dpTable}, {"recursionTree", links.recursionTree},
                {"lineChart", links.lineChart}};
    if (!links.error.empty()) out["error"] = links.error;
    return out;
}

#else

struct NoBridgesData {};
NoBridgesData buildBridgesData(const Session&) { return {}; }
json runBridges(NoBridgesData) { return nullptr; }   // JSON null: no links

#endif


// Small helpers for routes

void sendJson(httplib::Response& res, int status, const json& body) {
    res.status = status;
    res.set_content(body.dump(), "application/json");
}

void sendError(httplib::Response& res, int status, const std::string& message) {
    sendJson(res, status, {{"error", message}});
}

bool parseBody(const httplib::Request& req, httplib::Response& res, json& body) {
    body = json::parse(req.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        sendError(res, 400, "Send a JSON object.");
        return false;
    }
    return true;
}

// Finds the session named in the body, or answers with the right error.
std::shared_ptr<Session> findSession(const json& body, httplib::Response& res, std::string& id) {
    if (!body.contains("sessionId") || !body["sessionId"].is_string()) {
        sendError(res, 400, "sessionId is required.");
        return nullptr;
    }
    id = body["sessionId"].get<std::string>();
    std::shared_ptr<Session> session = g_sessions.find(id);
    if (!session) sendError(res, 404, "Unknown or expired session. Start a new game.");
    return session;
}

// Letters only, 1 to 3 of them, stored in upper case. Empty result = invalid.
std::string cleanInitials(const std::string& raw) {
    if (raw.empty() || raw.size() > 3) return "";
    std::string out;
    for (unsigned char c : raw) {
        if (!std::isalpha(c) || c > 127) return "";
        out += static_cast<char>(std::toupper(c));
    }
    return out;
}

LlmContext makeContext(LlmEvent event, const GameState& g, double nextOdds) {
    LlmContext ctx;
    ctx.event = event;
    ctx.balanceCents = g.balanceCents;
    ctx.startCents = START_CENTS;
    ctx.lastWagerCents = g.lastWagerCents;
    ctx.lastOdds = g.lastOdds;
    ctx.lastWon = g.lastWon;
    ctx.lastProfitCents = g.lastProfitCents;
    ctx.nextOdds = nextOdds;
    ctx.deaths = g.deaths;
    ctx.checkpoints = g.checkpointsReached;
    return ctx;
}

const char* resultName(StepResult r) {
    switch (r) {
        case StepResult::Moved:   return "moved";
        case StepResult::Blocked: return "blocked";
        case StepResult::Jumped:  return "jumped";
        case StepResult::Died:    return "died";
    }
    return "moved";
}

// ---------------------------------------------------------------------------
// Routes
// ---------------------------------------------------------------------------

// POST /start   { initials }  ->  { sessionId, balanceCents, odds }
void routeStart(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    if (!body.contains("initials") || !body["initials"].is_string()) {
        return sendError(res, 400, "initials is required.");
    }
    const std::string initials = cleanInitials(body["initials"].get<std::string>());
    if (initials.empty()) return sendError(res, 400, "Initials must be 1 to 3 letters.");

    auto created = g_sessions.create();
    if (!created.second) return sendError(res, 503, "The server is full. Try again soon.");

    Session& s = *created.second;
    std::lock_guard<std::mutex> lock(s.mu);
    s.initials = initials;
    const double odds = probability::stretchSurvival(s.game.position);
    g_llm.requestLine(created.first, makeContext(LlmEvent::BeforeWager, s.game, odds));

    sendJson(res, 200, {{"sessionId", created.first}, {"balanceCents", s.game.balanceCents}, {"odds", odds}});
}

// POST /wager   { sessionId, wagerCents }  ->  { wagerCents, balanceCents, odds, payoutCents }
// The server rolls the 10 squares here and keeps them secret.
void routeWager(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    std::string id;
    std::shared_ptr<Session> session = findSession(body, res, id);
    if (!session) return;
    if (!body.contains("wagerCents") || !body["wagerCents"].is_number_integer()) {
        return sendError(res, 400, "wagerCents must be a whole number of cents.");
    }
    const long long cents = body["wagerCents"].get<long long>();

    std::lock_guard<std::mutex> lock(session->mu);
    GameState& g = session->game;
    if (const char* problem = checkWager(g, cents)) return sendError(res, 409, problem);

    const double odds = probability::stretchSurvival(g.position);
    std::vector<probability::Square> squares;
    {
        std::lock_guard<std::mutex> rngLock(g_rngMutex);
        squares = probability::rollStretch(g.position, rng());
    }
    placeWager(g, static_cast<long>(cents), odds, std::move(squares));
    session->lastStretchStart = g.stretchStart;

    sendJson(res, 200, {{"wagerCents", g.wagerCents}, {"balanceCents", g.balanceCents},
                        {"odds", odds}, {"payoutCents", payoutCents(g.wagerCents, odds)}});
}

// POST /step   { sessionId, action: "forward" | "up" }
//   -> { result, position, balanceCents, rewardCents, atCheckpoint, nextOdds,
//        gameOver, bridges, fellAt }
// nextOdds is a number when a new wager is due (checkpoint or after a death),
// otherwise null. bridges is filled in only when the game is over. fellAt is
// the square the player fell on, only when result is "died".
void routeStep(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    std::string id;
    std::shared_ptr<Session> session = findSession(body, res, id);
    if (!session) return;
    if (!body.contains("action") || !body["action"].is_string()) {
        return sendError(res, 400, "action must be \"forward\" or \"up\".");
    }
    const std::string name = body["action"].get<std::string>();
    if (name != "forward" && name != "up") return sendError(res, 400, "action must be \"forward\" or \"up\".");
    const Action action = (name == "up") ? Action::Up : Action::Forward;

    json reply;
    bool sendBridges = false;
#ifndef WAGER_NO_BRIDGES
    bridges_view::GameData bridgesData;
#else
    NoBridgesData bridgesData;
#endif
    {
        std::lock_guard<std::mutex> lock(session->mu);
        GameState& g = session->game;
        if (g.gameOver) return sendError(res, 409, "The game is over.");
        if (!g.walking) return sendError(res, 409, "Place a wager before moving.");

        const StepOutcome out = step(g, action);

        const bool wagerDue = !g.walking && !g.gameOver;
        double nextOdds = 0.0;
        if (wagerDue) nextOdds = probability::stretchSurvival(g.position);

        if (out.result == StepResult::Died && !g.gameOver) {
            g_llm.requestLine(id, makeContext(LlmEvent::AfterDeath, g, nextOdds));
        } else if (out.reachedCheckpoint) {
            const LlmEvent event = (g.balanceCents > START_CENTS) ? LlmEvent::PlayerAhead : LlmEvent::Checkpoint;
            g_llm.requestLine(id, makeContext(event, g, nextOdds));
        }

        reply = {{"result", resultName(out.result)}, {"position", g.position},
                 {"balanceCents", g.balanceCents}, {"rewardCents", out.rewardCents},
                 {"atCheckpoint", out.reachedCheckpoint},
                 {"nextOdds", wagerDue ? json(nextOdds) : json(nullptr)},
                 {"gameOver", g.gameOver}, {"bridges", nullptr}};
        if (out.result == StepResult::Died) reply["fellAt"] = out.squareIndex;

        if (g.gameOver) {                        // the game ends here: no score is saved
            sendBridges = true;
            bridgesData = buildBridgesData(*session);
            g_llm.endSession(id);
        }
    }
    if (sendBridges) {
        reply["bridges"] = runBridges(std::move(bridgesData));   // lock is released while uploading
        g_sessions.remove(id);
    }
    sendJson(res, 200, reply);
}

// POST /dialogue   { sessionId }  ->  { line }     line is "" while the LLM is thinking
void routeDialogue(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    std::string id;
    if (!findSession(body, res, id)) return;
    sendJson(res, 200, {{"line", g_llm.pollLine(id)}});
}

// POST /exit   { sessionId, confirmed? }
//   confirmed omitted or true: leave the game, save the score, run BRIDGES.
//     -> { exited: true, scoreCents, scores, bridges }
//   confirmed false: the player only clicked Exit. HOUSE gets one attempt to
//     change their mind (poll /dialogue for it); the game goes on.
//     -> { exited: false }
void routeExit(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    std::string id;
    std::shared_ptr<Session> session = findSession(body, res, id);
    if (!session) return;
    const bool confirmed = !(body.contains("confirmed") && body["confirmed"] == false);

#ifndef WAGER_NO_BRIDGES
    bridges_view::GameData bridgesData;
#else
    NoBridgesData bridgesData;
#endif
    long long score = 0;
    {
        std::lock_guard<std::mutex> lock(session->mu);
        GameState& g = session->game;
        if (g.gameOver) return sendError(res, 409, "The game is over.");
        if (!atCheckpoint(g)) return sendError(res, 409, "You can only exit at a checkpoint.");

        if (!confirmed) {
            const double nextOdds = probability::stretchSurvival(g.position);
            g_llm.requestLine(id, makeContext(LlmEvent::TryingToExit, g, nextOdds));
            return sendJson(res, 200, {{"exited", false}});
        }
        score = g.balanceCents;
        g_scores->add(session->initials, score);
        bridgesData = buildBridgesData(*session);
        g_llm.endSession(id);
    }
    g_sessions.remove(id);

    json reply = {{"exited", true}, {"scoreCents", score},
                  {"scores", scoresToJson(g_scores->top(TOP_SCORES))}};
    reply["bridges"] = runBridges(std::move(bridgesData));
    sendJson(res, 200, reply);
}

// GET /scores   ->  { scores: [ { initials, scoreCents }, ... ] }
void routeScores(const httplib::Request&, httplib::Response& res) {
    sendJson(res, 200, {{"scores", scoresToJson(g_scores->top(TOP_SCORES))}});
}

// ---------------------------------------------------------------------------
// Startup
// ---------------------------------------------------------------------------

// The folder that holds index.html: FRONTEND_DIR, or the first of the usual
// places that has one. Never falls back to the repository root, so the C++
// sources are not served by accident.
std::string findFrontendDir() {
    std::vector<std::string> candidates;
    if (const char* env = std::getenv("FRONTEND_DIR")) {
        std::error_code ignored;
        if (!fs::exists(fs::path(env) / "index.html", ignored)) {
            std::cerr << "FRONTEND_DIR=" << env << " has no index.html; looking in the usual places.\n";
        }
        candidates.push_back(env);
    }
    for (const char* dir : {"../Frontend", "../frontend", "Frontend", "frontend"}) candidates.push_back(dir);
    for (const std::string& dir : candidates) {
        std::error_code ignored;
        if (fs::exists(fs::path(dir) / "index.html", ignored)) return dir;
    }
    return "";
}

}  // namespace

int main() {
    const char* scoresPath = std::getenv("SCORES_FILE");
    g_scores = std::make_unique<ScoreBoard>(scoresPath ? scoresPath : "scores.txt");

    int port = config::PORT;
    if (const char* env = std::getenv("PORT")) {
        const int value = std::atoi(env);
        if (value > 0 && value < 65536) port = value;
    }

    httplib::Server server;
    server.set_payload_max_length(MAX_BODY_BYTES);

    // httplib sets SO_REUSEPORT by default, which lets a second copy of this
    // program listen on the same port and quietly split the traffic with the
    // first one (sessions would "expire" at random). Use SO_REUSEADDR only, so
    // starting a second copy fails with a clear message instead.
    server.set_socket_options([](auto sock) {
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_REUSEADDR, 1);
    });

    server.set_exception_handler([](const httplib::Request&, httplib::Response& res, std::exception_ptr) {
        sendError(res, 500, "Something went wrong on the server.");
    });
    server.set_error_handler([](const httplib::Request& req, httplib::Response& res) {
        if (res.body.empty()) sendError(res, res.status, "Not found: " + req.path);
    });
    // The team edits the frontend while the server runs: never let the browser reuse an old copy.
    server.set_post_routing_handler([](const httplib::Request&, httplib::Response& res) {
        res.set_header("Cache-Control", "no-cache");
    });

    server.Post("/start", routeStart);
    server.Post("/wager", routeWager);
    server.Post("/step", routeStep);
    server.Post("/dialogue", routeDialogue);
    server.Post("/exit", routeExit);
    server.Get("/scores", routeScores);

    const std::string frontend = findFrontendDir();
    if (frontend.empty()) {
        std::cerr << "Frontend folder not found (no index.html). Only the routes are being served.\n"
                  << "Set FRONTEND_DIR to the folder that holds index.html.\n";
    } else if (!server.set_mount_point("/", frontend)) {
        std::cerr << "Could not serve the frontend folder: " << frontend << "\n";
    } else {
        std::cout << "Serving the frontend from " << fs::absolute(frontend).lexically_normal().string() << "\n";
    }

    std::cout << "Wager Platformer server on port " << port << "\n"
              << "  LLM:     " << (config::llmApiKey().empty() ? "no ANTHROPIC_API_KEY set, using canned lines" : "enabled") << "\n";
#ifdef WAGER_NO_BRIDGES
    std::cout << "  BRIDGES: compiled out (WAGER_NO_BRIDGES)\n";
#else
    std::cout << "  BRIDGES: " << (std::getenv("BRIDGES_API_KEY") ? "credentials found" : "no BRIDGES_API_KEY set, visualization skipped") << "\n";
#endif
    const char* codespace = std::getenv("CODESPACE_NAME");
    const char* domain = std::getenv("GITHUB_CODESPACES_PORT_FORWARDING_DOMAIN");
    if (codespace != nullptr && domain != nullptr) {
        std::cout << "  Codespace URL: https://" << codespace << "-" << port << "." << domain << "/\n";
    } else {
        std::cout << "  Local URL: http://localhost:" << port << "/\n";
    }
    std::cout.flush();

    // 0.0.0.0, not localhost: a Codespace forwards the port from outside the container.
    if (!server.listen("0.0.0.0", port)) {
        std::cerr << "Could not listen on port " << port << " (already in use?).\n";
        return 1;
    }
    return 0;
}