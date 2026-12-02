// main.cpp - HTTP server and routes for the Wager Platformer.
//
// One program serves everything: the JSON routes below AND the frontend files
// (index.html, style.css, game.js, api.js). Because the page and the routes
// share one address, the browser needs no CORS setup and api.js can leave
// SERVER_URL empty. This is the simplest setup for a GitHub Codespace.
//
// ----------------------------------------------------------------------------
// BUILD (from the backend/ folder; needs libssl-dev and libcurl4-openssl-dev)
//   ./build.sh          finds BRIDGES in ~/bridges-cxx if it is there
// or by hand (one command, one line):
//   g++ -std=c++17 -O2 -pthread -DCPPHTTPLIB_OPENSSL_SUPPORT -I/path/to/bridges/include
//       main.cpp -o wager_server -lssl -lcrypto -lcurl
// While BRIDGES is not installed yet, add -DWAGER_NO_BRIDGES and drop the
// BRIDGES include and -lcurl; everything else still works.
// Without -DCPPHTTPLIB_OPENSSL_SUPPORT the LLM cannot reach the HTTPS API.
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
// MONEY is whole dollars everywhere. llm_client.h and bridgesView.h still
// count in cents, so this file multiplies by 100 when it hands money to them.
//
// REPLIES (names from blueprint.md)
//   state   { initials, money, wager, level, position, checkpointPosition, phase, odds }
//   /step   { move: "walk"|"hop"|"jump"|"none", exploded, outcome: "continue"|"checkpoint"|"died"|"gameover",
//             reward, state, bridges }

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "config.h"
#include "third_party/httplib.h"
#include "third_party/json.hpp"

#include "llm_client.h"
#include "gameState.h"   // also includes probability.h

// BRIDGES is large, so it is included here and only here. The teammate's file
// is named bridgesView.h while the README says bridges_view.h; accept either.
#ifndef WAGER_NO_BRIDGES
#  if __has_include("bridgesView.h")
#    include "bridgesView.h"
#  else
#    include "bridges_view.h"
#  endif
#endif

using namespace std;

namespace {

using json = nlohmann::json;
using steadyClock = chrono::steady_clock;
namespace fs = filesystem;

constexpr size_t maxSessions = 500;
constexpr auto sessionIdleLimit = chrono::hours(2);
constexpr int bridgesWaitSeconds = 10;     // how long a response waits for the BRIDGES upload
constexpr size_t maxBodyBytes = 4096;

LlmClient llm;

// 32 hex characters from the operating system's random source.
string newSessionId() {
    random_device device;
    char text[40];
    snprintf(text, sizeof text, "%08x%08x%08x%08x", device(), device(), device(), device());
    return text;
}


// Sessions: one per player


struct playerSession {
    mutex mu;                 // held while a route reads or changes this game
    gameState game;
    steadyClock::time_point lastUsed = steadyClock::now();
};

class sessionStore {
public:
    // Returns null when the server is full.
    pair<string, shared_ptr<playerSession>> create() {
        lock_guard<mutex> lock(mu_);
        if (sessions_.size() >= maxSessions) dropIdle();
        if (sessions_.size() >= maxSessions) return {"", nullptr};
        string id = newSessionId();
        auto session = make_shared<playerSession>();
        sessions_[id] = session;
        return {id, session};
    }

    shared_ptr<playerSession> find(const string& id) {
        lock_guard<mutex> lock(mu_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) return nullptr;
        it->second->lastUsed = steadyClock::now();
        return it->second;
    }

    void remove(const string& id) {
        lock_guard<mutex> lock(mu_);
        sessions_.erase(id);
    }

private:
    void dropIdle() {
        const auto now = steadyClock::now();
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            if (now - it->second->lastUsed > sessionIdleLimit) {
                llm.endSession(it->first);
                it = sessions_.erase(it);
            } else {
                ++it;
            }
        }
    }

    mutex mu_;
    unordered_map<string, shared_ptr<playerSession>> sessions_;
};

sessionStore sessions;

json scoresToJson(const vector<scoreEntry>& scores) {
    json list = json::array();
    for (const scoreEntry& s : scores) list.push_back({{"initials", s.initials}, {"money", s.money}});
    return list;
}

// What the browser is allowed to see. The hidden squares are never sent.
json stateToJson(const gameState& g) {
    return {{"initials", g.initials},
            {"money", g.money},
            {"wager", g.wagerAmount},
            {"level", g.level},
            {"position", g.position},
            {"checkpointPosition", g.checkpointPosition},
            {"phase", toString(g.phase)},
            {"odds", g.odds}};
}

// BRIDGES (runs once, when the game ends)

#ifndef WAGER_NO_BRIDGES

// Call with the session locked: copies everything BRIDGES needs.
bridges_view::GameData buildBridgesData(playerSession& s) {
    bridges_view::GameData data;
    // The recursion tree fills this level's row first, so the table is copied after it.
    const vector<probability::treeNode> tree = probability::recursionTree(s.game.dp, s.game.level);
    data.dpTable = s.game.dp;
    for (const probability::treeNode& n : tree) {
        bridges_view::RecursionNode node;
        node.label = n.label;
        node.left = n.left;
        node.right = n.right;
        data.recursionTree.push_back(node);
    }
    // One history point per finished stretch: stretch number 1, 2, 3, ...
    for (size_t i = 0; i < s.game.history.size(); ++i) {
        const historyPoint& point = s.game.history[i];
        data.stretchNumber.push_back(static_cast<int>(i + 1));
        data.survivalProbability.push_back(point.probability);
        data.moneyCents.push_back(point.money * 100);   // bridgesView.h counts in cents
    }
    return data;
}

// Uploads on a separate thread and waits a few seconds for the links. If the
// upload is slow the response goes out without them and the thread finishes
// on its own. Never throws; failures come back in "error".
json runBridges(bridges_view::GameData data) {
    auto linkPromise = make_shared<promise<bridges_view::Links>>();
    future<bridges_view::Links> linkFuture = linkPromise->get_future();
    thread([linkPromise, data]() {
        try {
            linkPromise->set_value(bridges_view::visualizeGame(data));
        } catch (...) {
            bridges_view::Links failed;
            failed.error = "BRIDGES upload failed.";
            linkPromise->set_value(failed);
        }
    }).detach();

    if (linkFuture.wait_for(chrono::seconds(bridgesWaitSeconds)) != future_status::ready) {
        return json::object({{"dpTable", ""}, {"recursionTree", ""}, {"lineChart", ""},
                             {"error", "The BRIDGES upload is taking too long."}});
    }
    const bridges_view::Links links = linkFuture.get();
    json out = {{"dpTable", links.dpTable}, {"recursionTree", links.recursionTree},
                {"lineChart", links.lineChart}};
    if (!links.error.empty()) out["error"] = links.error;
    return out;
}

#else

struct noBridgesData {};
noBridgesData buildBridgesData(playerSession&) { return {}; }
json runBridges(noBridgesData) { return nullptr; }   // JSON null: no links

#endif


// Small helpers for routes

void sendJson(httplib::Response& res, int status, const json& body) {
    res.status = status;
    res.set_content(body.dump(), "application/json");
}

void sendError(httplib::Response& res, int status, const string& message) {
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
shared_ptr<playerSession> findSession(const json& body, httplib::Response& res, string& id) {
    if (!body.contains("sessionId") || !body["sessionId"].is_string()) {
        sendError(res, 400, "sessionId is required.");
        return nullptr;
    }
    id = body["sessionId"].get<string>();
    shared_ptr<playerSession> session = sessions.find(id);
    if (!session) sendError(res, 404, "Unknown or expired session. Start a new game.");
    return session;
}

// llm_client.h counts in cents, so dollars are multiplied by 100 here.
LlmContext makeContext(LlmEvent event, const gameState& g) {
    LlmContext ctx;
    ctx.event = event;
    ctx.balanceCents = static_cast<long>(g.money * 100);
    ctx.startCents = static_cast<long>(wager::START_MONEY * 100);
    ctx.lastWagerCents = static_cast<long>(g.lastWager * 100);
    ctx.lastOdds = g.lastOdds;
    ctx.lastWon = g.lastWon;
    ctx.lastProfitCents = static_cast<long>(g.lastProfit * 100);
    ctx.nextOdds = g.odds;
    ctx.deaths = g.deaths;
    ctx.checkpoints = g.checkpointsReached;
    return ctx;
}

// ---------------------------------------------------------------------------
// Routes
// ---------------------------------------------------------------------------

// POST /start   { initials }  ->  { sessionId, state }
void routeStart(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string initials;
    if (body.contains("initials") && body["initials"].is_string()) {
        initials = body["initials"].get<string>();
    }

    auto created = sessions.create();
    if (!created.second) return sendError(res, 503, "The server is full. Try again soon.");

    playerSession& s = *created.second;
    lock_guard<mutex> lock(s.mu);
    const char* seed = getenv("WAGER_SEED");
    if (seed != nullptr && *seed != '\0') {
        s.game.seedRandom(static_cast<unsigned>(strtoul(seed, nullptr, 10)));
    }
    s.game.startGame(initials);   // cleans the initials ("AAA" if empty)
    llm.requestLine(created.first, makeContext(LlmEvent::BeforeWager, s.game));

    sendJson(res, 200, {{"sessionId", created.first}, {"state", stateToJson(s.game)}});
}

// POST /wager   { sessionId, wager }  ->  { state }
// The server rolls the 10 squares here and keeps them secret.
void routeWager(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string id;
    shared_ptr<playerSession> session = findSession(body, res, id);
    if (!session) return;
    if (!body.contains("wager") || !body["wager"].is_number_integer()) {
        return sendError(res, 400, "The wager must be a whole number of dollars.");
    }
    const long long amount = body["wager"].get<long long>();

    lock_guard<mutex> lock(session->mu);
    const string problem = session->game.placeWager(amount);
    if (!problem.empty()) return sendError(res, 409, problem);

    sendJson(res, 200, {{"state", stateToJson(session->game)}});
}

// POST /step   { sessionId, action: "forward" | "up" | "land" }
//   "land" closes the jump window when the browser lands the player.
//   -> { move, exploded, outcome, reward, state, bridges }
// bridges is filled in only when the outcome is "gameover".
void routeStep(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string id;
    shared_ptr<playerSession> session = findSession(body, res, id);
    if (!session) return;
    playerAction action = playerAction::forward;
    if (!body.contains("action") || !body["action"].is_string() ||
        !actionFromString(body["action"].get<string>(), action)) {
        return sendError(res, 400, "action must be \"forward\", \"up\" or \"land\".");
    }

    json reply;
    bool gameOver = false;
#ifndef WAGER_NO_BRIDGES
    bridges_view::GameData bridgesData;
#else
    noBridgesData bridgesData;
#endif
    {
        lock_guard<mutex> lock(session->mu);
        gameState& g = session->game;
        const stepOutcome out = g.step(action);
        if (!out.valid) return sendError(res, 409, out.error);

        if (out.outcome == outcomeKind::died) {
            llm.requestLine(id, makeContext(LlmEvent::AfterDeath, g));
        } else if (out.outcome == outcomeKind::checkpoint) {
            const LlmEvent event = (g.money > wager::START_MONEY) ? LlmEvent::PlayerAhead : LlmEvent::Checkpoint;
            llm.requestLine(id, makeContext(event, g));
        }

        reply = {{"move", toString(out.move)},
                 {"exploded", out.exploded},
                 {"outcome", toString(out.outcome)},
                 {"reward", out.reward},
                 {"state", stateToJson(g)},
                 {"bridges", nullptr}};

        if (out.outcome == outcomeKind::gameOver) {   // the game ends here: no score is saved
            gameOver = true;
            bridgesData = buildBridgesData(*session);
            llm.endSession(id);
        }
    }
    if (gameOver) {
        reply["bridges"] = runBridges(move(bridgesData));   // lock is released while uploading
        sessions.remove(id);
    }
    sendJson(res, 200, reply);
}

// POST /dialogue   { sessionId }  ->  { line }     line is "" while the LLM is thinking
void routeDialogue(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string id;
    if (!findSession(body, res, id)) return;
    sendJson(res, 200, {{"line", llm.pollLine(id)}});
}

// POST /exit   { sessionId, confirmed? }   (at a checkpoint, or right after a death)
//   confirmed omitted or true: leave the game, save the score, run BRIDGES.
//     -> { exited: true, score, scores, bridges }
//   confirmed false: the player only clicked Exit. HOUSE gets one attempt to
//     change their mind (poll /dialogue for it); the game goes on.
//     -> { exited: false }
void routeExit(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string id;
    shared_ptr<playerSession> session = findSession(body, res, id);
    if (!session) return;
    const bool confirmed = !(body.contains("confirmed") && body["confirmed"] == false);

#ifndef WAGER_NO_BRIDGES
    bridges_view::GameData bridgesData;
#else
    noBridgesData bridgesData;
#endif
    long long score = 0;
    string initials;
    {
        lock_guard<mutex> lock(session->mu);
        gameState& g = session->game;

        if (!confirmed) {
            if (!g.canExit()) return sendError(res, 409, "You can only exit at a checkpoint or right after a death.");
            llm.requestLine(id, makeContext(LlmEvent::TryingToExit, g));
            return sendJson(res, 200, {{"exited", false}});
        }
        const string problem = g.exitGame();
        if (!problem.empty()) return sendError(res, 409, problem);

        score = g.finalScore;
        initials = g.initials;
        bridgesData = buildBridgesData(*session);
        llm.endSession(id);
    }
    sessions.remove(id);
    saveScore(initials, score);

    json reply = {{"exited", true}, {"score", score},
                  {"scores", scoresToJson(topScores(wager::TOP_SCORES_SHOWN))}};
    reply["bridges"] = runBridges(move(bridgesData));
    sendJson(res, 200, reply);
}

// GET /scores   ->  { scores: [ { initials, money }, ... ] }
void routeScores(const httplib::Request&, httplib::Response& res) {
    sendJson(res, 200, {{"scores", scoresToJson(topScores(wager::TOP_SCORES_SHOWN))}});
}

// ---------------------------------------------------------------------------
// Startup
// ---------------------------------------------------------------------------

// The folder that holds index.html: FRONTEND_DIR, or the first of the usual
// places that has one. Never falls back to the repository root, so the C++
// sources are not served by accident.
string findFrontendDir() {
    vector<string> candidates;
    if (const char* env = getenv("FRONTEND_DIR")) {
        error_code ignored;
        if (!fs::exists(fs::path(env) / "index.html", ignored)) {
            cerr << "FRONTEND_DIR=" << env << " has no index.html; looking in the usual places.\n";
        }
        candidates.push_back(env);
    }
    for (const char* dir : {"../Frontend", "../frontend", "Frontend", "frontend"}) candidates.push_back(dir);
    for (const string& dir : candidates) {
        error_code ignored;
        if (fs::exists(fs::path(dir) / "index.html", ignored)) return dir;
    }
    return "";
}

}  // namespace

int main() {
    int port = config::PORT;
    if (const char* env = getenv("PORT")) {
        const int value = atoi(env);
        if (value > 0 && value < 65536) port = value;
    }

    httplib::Server server;
    server.set_payload_max_length(maxBodyBytes);

    // httplib sets SO_REUSEPORT by default, which lets a second copy of this
    // program listen on the same port and quietly split the traffic with the
    // first one (sessions would "expire" at random). Use SO_REUSEADDR only, so
    // starting a second copy fails with a clear message instead.
    server.set_socket_options([](auto sock) {
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_REUSEADDR, 1);
    });

    server.set_exception_handler([](const httplib::Request&, httplib::Response& res, exception_ptr) {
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

    const string frontend = findFrontendDir();
    if (frontend.empty()) {
        cerr << "Frontend folder not found (no index.html). Only the routes are being served.\n"
                  << "Set FRONTEND_DIR to the folder that holds index.html.\n";
    } else if (!server.set_mount_point("/", frontend)) {
        cerr << "Could not serve the frontend folder: " << frontend << "\n";
    } else {
        cout << "Serving the frontend from " << fs::absolute(frontend).lexically_normal().string() << "\n";
    }

    // The Anthropic API is HTTPS only, so httplib needs OpenSSL to reach it.
    string llmStatus = "enabled";
    if (config::llmApiKey().empty()) {
        llmStatus = "no ANTHROPIC_API_KEY set, using canned lines";
    }
#ifndef CPPHTTPLIB_OPENSSL_SUPPORT
    else if (config::llmHost().rfind("https://", 0) == 0) {
        llmStatus = "key found, but this build has no HTTPS support, using canned lines "
                    "(rebuild with backend/build.sh)";
    }
#endif
    cout << "Wager Platformer server on port " << port << "\n"
              << "  Scores:  " << scoresFilePath() << "\n"
              << "  LLM:     " << llmStatus << "\n";
#ifdef WAGER_NO_BRIDGES
    cout << "  BRIDGES: compiled out (WAGER_NO_BRIDGES)\n";
#else
    cout << "  BRIDGES: " << (getenv("BRIDGES_API_KEY") ? "credentials found" : "no BRIDGES_API_KEY set, visualization skipped") << "\n";
#endif
    const char* codespace = getenv("CODESPACE_NAME");
    const char* domain = getenv("GITHUB_CODESPACES_PORT_FORWARDING_DOMAIN");
    if (codespace != nullptr && domain != nullptr) {
        cout << "  Codespace URL: https://" << codespace << "-" << port << "." << domain << "/\n";
    } else {
        cout << "  Local URL: http://localhost:" << port << "/\n";
    }
    cout.flush();

    // 0.0.0.0, not localhost: a Codespace forwards the port from outside the container.
    if (!server.listen("0.0.0.0", port)) {
        cerr << "Could not listen on port " << port << " (already in use?).\n";
        return 1;
    }
    return 0;
}