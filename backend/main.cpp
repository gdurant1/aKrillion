#include <algorithm>
#include <atomic>
#include <cctype>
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


#if __has_include("httplib.h")
#  include "httplib.h"
#else
#  include "third_party/httplib.h"
#endif
#if __has_include("json.hpp")
#  include "json.hpp"
#else
#  include "third_party/json.hpp"
#endif

#if __has_include("llmClient.h")
#  include "llmClient.h"
#else
#  include "llm_client.h"
#endif
#include "probability.h"
#if __has_include("gameState.h")
#  include "gameState.h"
#else
#  include "game_state.h"
#endif

#ifndef WAGER_NO_BRIDGES
#  if __has_include("bridgesView.h")
#    include "bridgesView.h"
#  else
#    include "bridges_view.h"
#  endif
#endif

using namespace std;
using namespace wager;

namespace {

using json = nlohmann::json;
using Clock = chrono::steady_clock;
namespace fs = filesystem;

constexpr size_t MAX_SESSIONS = 500;
constexpr auto SESSION_IDLE_LIMIT = chrono::hours(2);
constexpr int BRIDGES_WAIT_SECONDS = 15;
constexpr size_t MAX_BODY_BYTES = 4096;

LlmClient g_llm;

string newSessionId() {
    random_device device;
    char text[40];
    snprintf(text, sizeof text, "%08x%08x%08x%08x", device(), device(), device(), device());
    return text;
}

struct Session {
    mutex mu;
    gameState game;
    int lastLevel = 1;
    Clock::time_point lastUsed = Clock::now();
};

class SessionStore {
public:
    pair<string, shared_ptr<Session>> create() {
        lock_guard<mutex> lock(mu_);
        if (sessions_.size() >= MAX_SESSIONS) dropIdle();
        if (sessions_.size() >= MAX_SESSIONS) return {"", nullptr};
        string id = newSessionId();
        auto session = make_shared<Session>();
        sessions_[id] = session;
        return {id, session};
    }

    shared_ptr<Session> find(const string& id) {
        lock_guard<mutex> lock(mu_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) return nullptr;
        it->second->lastUsed = Clock::now();
        return it->second;
    }

    void remove(const string& id) {
        lock_guard<mutex> lock(mu_);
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

    mutex mu_;
    unordered_map<string, shared_ptr<Session>> sessions_;
};

SessionStore g_sessions;

#ifndef WAGER_NO_BRIDGES

template <class L>
auto programMapOf(const L& links, int) -> decltype(string(links.programMap)) { return links.programMap; }
template <class L>
string programMapOf(const L&, long) { return ""; }

bridges_view::GameData buildBridgesData(Session& s) {
    bridges_view::GameData data;
    data.dpTable = s.game.dp;
    for (const probability::treeNode& n : probability::recursionTree(s.game.dp, s.lastLevel)) {
        bridges_view::RecursionNode node;
        node.label = n.label;
        node.left = n.left;
        node.right = n.right;
        data.recursionTree.push_back(node);
    }
    int number = 0;
    for (const historyPoint& h : s.game.history) {
        data.stretchNumber.push_back(++number);
        data.survivalProbability.push_back(h.probability);
        data.moneyCents.push_back(h.money * 100);
    }
    return data;
}

json runBridges(bridges_view::GameData data) {
    auto result = make_shared<promise<bridges_view::Links>>();
    future<bridges_view::Links> links = result->get_future();
    thread([result, data]() {
        try {
            result->set_value(bridges_view::visualizeGame(data));
        } catch (...) {
            bridges_view::Links failed;
            failed.error = "BRIDGES upload failed.";
            result->set_value(failed);
        }
    }).detach();

    if (links.wait_for(chrono::seconds(BRIDGES_WAIT_SECONDS)) != future_status::ready) {
        return json::object({{"dpTable", ""}, {"recursionTree", ""}, {"lineChart", ""}, {"programMap", ""},
                             {"error", "The BRIDGES upload is taking too long."}});
    }
    const bridges_view::Links done = links.get();
    json out = {{"dpTable", done.dpTable}, {"recursionTree", done.recursionTree},
                {"lineChart", done.lineChart}, {"programMap", programMapOf(done, 0)}};
    if (!done.error.empty()) out["error"] = done.error;
    return out;
}

#else

struct NoBridgesData {};
NoBridgesData buildBridgesData(Session&) { return {}; }
json runBridges(NoBridgesData) { return nullptr; }

#endif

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

shared_ptr<Session> findSession(const json& body, httplib::Response& res, string& id) {
    if (!body.contains("sessionId") || !body["sessionId"].is_string()) {
        sendError(res, 400, "sessionId is required.");
        return nullptr;
    }
    id = body["sessionId"].get<string>();
    shared_ptr<Session> session = g_sessions.find(id);
    if (!session) sendError(res, 404, "Unknown or expired session. Start a new game.");
    return session;
}

string cleanInitials(const string& raw) {
    if (raw.empty() || raw.size() > 3) return "";
    string out;
    for (unsigned char c : raw) {
        if (c > 127 || !isalpha(c)) return "";
        out += static_cast<char>(toupper(c));
    }
    return out;
}

json stateToJson(const gameState& g) {
    return {{"initials", g.initials}, {"money", g.money}, {"wager", g.wagerAmount},
            {"level", g.level}, {"position", g.position}, {"checkpointPosition", g.checkpointPosition},
            {"phase", toString(g.phase)}, {"odds", g.odds}};
}

json scoresToJson() {
    json list = json::array();
    for (const scoreEntry& s : topScores(TOP_SCORES_SHOWN)) list.push_back({{"initials", s.initials}, {"money", s.money}});
    return list;
}

LlmContext makeContext(LlmEvent event, const gameState& g) {
    LlmContext ctx;
    ctx.event = event;
    ctx.balanceCents = static_cast<long>(g.money * 100);
    ctx.startCents = static_cast<long>(START_MONEY * 100);
    ctx.lastWagerCents = static_cast<long>(g.lastWager * 100);
    ctx.lastOdds = g.lastOdds;
    ctx.lastWon = g.lastWon;
    ctx.lastProfitCents = static_cast<long>(g.lastProfit * 100);
    ctx.nextOdds = g.odds;
    ctx.deaths = g.deaths;
    ctx.checkpoints = g.checkpointsReached;
    return ctx;
}

void routeStart(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    if (!body.contains("initials") || !body["initials"].is_string()) {
        return sendError(res, 400, "initials is required.");
    }
    const string initials = cleanInitials(body["initials"].get<string>());
    if (initials.empty()) return sendError(res, 400, "Initials must be 1 to 3 letters.");

    auto created = g_sessions.create();
    if (!created.second) return sendError(res, 503, "The server is full. Try again soon.");

    Session& s = *created.second;
    lock_guard<mutex> lock(s.mu);
    static atomic<unsigned long long> counter{0};
    if (const char* seed = getenv("WAGER_SEED")) {
        s.game.seedRandom(static_cast<unsigned>(strtoull(seed, nullptr, 10) + counter++));
    }
    s.game.startGame(initials);
    g_llm.requestLine(created.first, makeContext(LlmEvent::BeforeWager, s.game));

    sendJson(res, 200, {{"sessionId", created.first}, {"state", stateToJson(s.game)}});
}

void routeWager(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string id;
    shared_ptr<Session> session = findSession(body, res, id);
    if (!session) return;
    if (!body.contains("wager") || !body["wager"].is_number_integer()) {
        return sendError(res, 400, "wager must be a whole number of dollars.");
    }

    lock_guard<mutex> lock(session->mu);
    gameState& g = session->game;
    const string error = g.placeWager(body["wager"].get<long long>());
    if (!error.empty()) return sendError(res, 409, error);
    session->lastLevel = g.level;

    sendJson(res, 200, {{"state", stateToJson(g)}});
}

void routeStep(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string id;
    shared_ptr<Session> session = findSession(body, res, id);
    if (!session) return;
    playerAction action;
    if (!body.contains("action") || !body["action"].is_string() ||
        !actionFromString(body["action"].get<string>(), action)) {
        return sendError(res, 400, "action must be \"forward\", \"up\" or \"land\".");
    }

    json reply;
    bool gameOver = false;
#ifndef WAGER_NO_BRIDGES
    bridges_view::GameData bridgesData;
#else
    NoBridgesData bridgesData;
#endif
    {
        lock_guard<mutex> lock(session->mu);
        gameState& g = session->game;
        const stepOutcome out = g.step(action);
        if (!out.valid) return sendError(res, 409, out.error);

        if (out.outcome == outcomeKind::died) {
            g_llm.requestLine(id, makeContext(LlmEvent::AfterDeath, g));
        } else if (out.outcome == outcomeKind::checkpoint) {
            const LlmEvent event = (g.money > START_MONEY) ? LlmEvent::PlayerAhead : LlmEvent::Checkpoint;
            g_llm.requestLine(id, makeContext(event, g));
        }

        reply = {{"move", toString(out.move)}, {"exploded", out.exploded},
                 {"outcome", toString(out.outcome)}, {"reward", out.reward},
                 {"state", stateToJson(g)}};

        if (out.outcome == outcomeKind::gameOver) {
            gameOver = true;
            bridgesData = buildBridgesData(*session);
            g_llm.endSession(id);
        }
    }
    if (gameOver) {
        reply["scores"] = scoresToJson();
        reply["bridges"] = runBridges(move(bridgesData));
        g_sessions.remove(id);
    }
    sendJson(res, 200, reply);
}

void routeDialogue(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string id;
    if (!findSession(body, res, id)) return;
    sendJson(res, 200, {{"line", g_llm.pollLine(id)}});
}

void routeExit(const httplib::Request& req, httplib::Response& res) {
    json body;
    if (!parseBody(req, res, body)) return;
    string id;
    shared_ptr<Session> session = findSession(body, res, id);
    if (!session) return;
    const bool confirmed = !(body.contains("confirmed") && body["confirmed"] == false);

#ifndef WAGER_NO_BRIDGES
    bridges_view::GameData bridgesData;
#else
    NoBridgesData bridgesData;
#endif
    long long score = 0;
    {
        lock_guard<mutex> lock(session->mu);
        gameState& g = session->game;
        if (!g.canExit()) return sendError(res, 409, "You can only exit at a checkpoint or right after a death.");

        if (!confirmed) {
            g_llm.requestLine(id, makeContext(LlmEvent::TryingToExit, g));
            return sendJson(res, 200, {{"exited", false}});
        }
        const string error = g.exitGame();
        if (!error.empty()) return sendError(res, 409, error);
        score = g.finalScore;
        saveScore(g.initials, score);
        bridgesData = buildBridgesData(*session);
        g_llm.endSession(id);
    }
    g_sessions.remove(id);

    json reply = {{"exited", true}, {"score", score}, {"scores", scoresToJson()}};
    reply["bridges"] = runBridges(move(bridgesData));
    sendJson(res, 200, reply);
}

void routeScores(const httplib::Request&, httplib::Response& res) {
    sendJson(res, 200, {{"scores", scoresToJson()}});
}

string findFrontendDir() {
    vector<string> candidates;
    if (const char* env = getenv("FRONTEND_DIR")) {
        error_code ignored;
        if (!fs::exists(fs::path(env) / "index.html", ignored)) {
            cerr << "FRONTEND_DIR=" << env << " has no index.html; looking in the usual places.\n";
        }
        candidates.push_back(env);
    }
#ifdef WAGER_FRONTEND_DIR
    candidates.push_back(WAGER_FRONTEND_DIR);
#endif
    for (const char* dir : {"../Frontend", "../frontend", "Frontend", "frontend"}) candidates.push_back(dir);
    for (const string& dir : candidates) {
        error_code ignored;
        if (fs::exists(fs::path(dir) / "index.html", ignored)) return dir;
    }
    return "";
}

}

int main() {
    int port = config::PORT;
    if (const char* env = getenv("PORT")) {
        const int value = atoi(env);
        if (value > 0 && value < 65536) port = value;
    }

    httplib::Server server;
    server.set_payload_max_length(MAX_BODY_BYTES);

    server.set_socket_options([](auto sock) {
        httplib::set_socket_opt(sock, SOL_SOCKET, SO_REUSEADDR, 1);
    });

    server.set_exception_handler([](const httplib::Request&, httplib::Response& res, exception_ptr) {
        sendError(res, 500, "Something went wrong on the server.");
    });
    server.set_error_handler([](const httplib::Request& req, httplib::Response& res) {
        if (res.body.empty()) sendError(res, res.status, "Not found: " + req.path);
    });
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

    cout << "Wager Platformer server on port " << port << "\n"
         << "  LLM:     " << (config::llmApiKey().empty() ? "no ANTHROPIC_API_KEY set, using canned lines" : "enabled") << "\n";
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

    if (!server.listen("0.0.0.0", port)) {
        cerr << "Could not listen on port " << port << " (already in use?).\n";
        return 1;
    }
    return 0;
}