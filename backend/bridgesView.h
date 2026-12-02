#ifndef BRIDGES_VIEW_H
#define BRIDGES_VIEW_H

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string>
#include <vector>

#include "Bridges.h"
#include "Array2D.h"
#include "BinTreeElement.h"
#include "LineChart.h"
#include "GraphAdjList.h"

namespace bridges_view {

struct RecursionNode {
    std::string label;
    int left = -1;
    int right = -1;
};

struct GameData {
    std::vector<std::vector<double>> dpTable;
    std::vector<RecursionNode> recursionTree;
    std::vector<int> stretchNumber;
    std::vector<double> survivalProbability;
    std::vector<long long> moneyCents;
};

struct Links {
    std::string dpTable;
    std::string recursionTree;
    std::string lineChart;
    std::string programMap;
    std::string error;
};

struct Credentials {
    std::string userId;
    std::string apiKey;
    int firstAssignment = 1;
};

// loads bridges credentials from environment variables
inline bool loadCredentials(Credentials& cred) {
    const char* user = std::getenv("BRIDGES_USER_ID");
    const char* key = std::getenv("BRIDGES_API_KEY");
    if (user == nullptr || key == nullptr || std::string(user).empty() || std::string(key).empty()) {
        return false;
    }
    cred.userId = user;
    cred.apiKey = key;

    const char* assignment = std::getenv("BRIDGES_ASSIGNMENT");
    if (assignment != nullptr) {
        int n = std::atoi(assignment);
        if (n > 0) {
            cred.firstAssignment = n;
        }
    }
    return true;
}

// formats a probability as a percent
inline std::string percentText(double p) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f%%", p * 100.0);
    return buffer;
}

// picks a cell color for a probability
inline std::string cellColor(double p) {
    if (p < 0.0) return "lightgray";
    if (p >= 0.66) return "green";
    if (p >= 0.33) return "gold";
    return "red";
}

// uploads the dp table and returns its link
inline std::string showDpTable(const Credentials& cred, int assignment, const GameData& data) {
    const std::size_t rows = data.dpTable.size();
    std::size_t cols = 0;
    for (const auto& row : data.dpTable) {
        cols = std::max(cols, row.size());
    }
    if (rows == 0 || cols == 0) {
        return "";
    }

    bridges::Bridges bridges(assignment, cred.userId, cred.apiKey);
    bridges.setTitle("DP table: cached probabilities");
    bridges.setDescription("Each cell is a cached probability. Green is likely, gold is middling, "
                           "red is unlikely, gray was never computed.");

    bridges::datastructure::Array2D<std::string> table(static_cast<int>(rows), static_cast<int>(cols));
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            const double p = (c < data.dpTable[r].size()) ? data.dpTable[r][c] : -1.0;
            const std::string text = (p < 0.0) ? "-" : percentText(p);
            auto& cell = table.getElement(static_cast<int>(r), static_cast<int>(c));
            cell.setValue(text);
            cell.setLabel(text);
            cell.setColor(cellColor(p));
        }
    }

    bridges.setDataStructure(table);
    bridges.visualize();
    return bridges.getVisualizeURL();
}

// uploads the recursion tree and returns its link
inline std::string showRecursionTree(const Credentials& cred, int assignment, const GameData& data) {
    if (data.recursionTree.empty()) {
        return "";
    }

    using Node = bridges::datastructure::BinTreeElement<std::string>;

    std::vector<std::unique_ptr<Node>> nodes;
    for (const auto& n : data.recursionTree) {
        nodes.emplace_back(new Node(n.label, n.label));
    }

    std::vector<bool> used(nodes.size(), false);
    used[0] = true;
    const int count = static_cast<int>(nodes.size());
    for (int i = 0; i < count; ++i) {
        const RecursionNode& n = data.recursionTree[i];
        if (n.left > i && n.left < count && !used[n.left]) {
            nodes[i]->setLeft(nodes[n.left].get());
            used[n.left] = true;
        }
        if (n.right > i && n.right < count && !used[n.right]) {
            nodes[i]->setRight(nodes[n.right].get());
            used[n.right] = true;
        }
    }

    bridges::Bridges bridges(assignment, cred.userId, cred.apiKey);
    bridges.setTitle("Recursion tree");
    bridges.setDescription("How a probability is defined in terms of earlier squares.");
    bridges.setDataStructure(nodes[0].get());
    bridges.visualize();
    return bridges.getVisualizeURL();
}

// uploads the probability and money chart and returns its link
inline std::string showLineChart(const Credentials& cred, int assignment, const GameData& data) {
    const std::size_t points = std::min({data.stretchNumber.size(),
                                         data.survivalProbability.size(),
                                         data.moneyCents.size()});
    if (points == 0) {
        return "";
    }

    std::vector<double> x;
    std::vector<double> probabilityPercent;
    std::vector<double> moneyDollars;
    for (std::size_t i = 0; i < points; ++i) {
        x.push_back(static_cast<double>(data.stretchNumber[i]));
        probabilityPercent.push_back(data.survivalProbability[i] * 100.0);
        moneyDollars.push_back(static_cast<double>(data.moneyCents[i]) / 100.0);
    }

    bridges::Bridges bridges(assignment, cred.userId, cred.apiKey);
    bridges.setTitle("Survival probability and money");
    bridges.setDescription("Survival probability (%) and the player's money ($) after each stretch.");

    bridges::datastructure::LineChart chart;
    chart.setTitle("Survival probability and money over time");
    chart.setXLabel("Stretch number");
    chart.setYLabel("Probability (%) and money ($)");
    chart.setDataSeries("Survival probability (%)", x, probabilityPercent);
    chart.setDataSeries("Money ($)", x, moneyDollars);

    bridges.setDataStructure(chart);
    bridges.visualize();
    return bridges.getVisualizeURL();
}

// uploads the program map and returns its link
inline std::string showProgramMap(const Credentials& cred, int assignment, const GameData&) {
    using Graph = bridges::datastructure::GraphAdjList<std::string, std::string>;

    struct Part {
        const char* key;
        const char* label;
        const char* color;
        double x;
        double y;
    };
    static const Part parts[] = {
        {"game",   "game.js: draws, keys, sounds",       "steelblue", -300,  200},
        {"api",    "api.js: fetch calls",                "steelblue", -300,    0},
        {"main",   "main.cpp: routes, sessions",         "orange",    -100,    0},
        {"state",  "gameState.h: money, rules, mines",   "green",      100,  200},
        {"prob",   "probability.h: odds, DP, recursion", "green",      300,  200},
        {"llm",    "llmClient.h: HOUSE character",       "purple",     100, -200},
        {"llmapi", "LLM API (Anthropic)",                "purple",     300, -200},
        {"scores", "scores.txt: high scores",            "gold",       300,    0},
        {"bview",  "bridgesView.h: visualizations",      "tomato",    -100, -200},
        {"bserver","BRIDGES server",                     "gold",      -300, -200},
    };
    struct Arrow {
        const char* from;
        const char* to;
        const char* label;
        bool atGameEnd;
    };
    static const Arrow arrows[] = {
        {"game",   "api",     "player input: initials, wager, Up/Forward, exit", false},
        {"api",    "game",    "result to animate: move, exploded, outcome",      false},
        {"api",    "main",    "HTTP JSON: /start /wager /step /dialogue /exit",  false},
        {"main",   "api",     "JSON reply: state, reward, LLM line",             false},
        {"main",   "state",   "wager, step action",                              false},
        {"state",  "main",    "new state, step result (mines stay hidden)",      false},
        {"state",  "prob",    "level: ask for odds, roll the 10 squares",        false},
        {"prob",   "state",   "odds, hidden squares",                            false},
        {"main",   "llm",     "event + numbers (balance, odds, last result)",    false},
        {"llm",    "main",    "one line of dialogue",                            false},
        {"llm",    "llmapi",  "prompt over HTTPS",                               false},
        {"llmapi", "llm",     "reply text",                                      false},
        {"state",  "scores",  "save score (exit only)",                          true},
        {"main",   "bview",   "history, DP table, recursion tree",               true},
        {"bview",  "bserver", "uploads 4 visualizations",                        true},
        {"bserver","bview",   "visualization links",                             true},
    };

    Graph graph;
    for (const Part& p : parts) {
        graph.addVertex(p.key, p.label);
    }
    for (const Arrow& a : arrows) {
        graph.addEdge(a.from, a.to, a.label);
    }
    for (const Part& p : parts) {
        graph.getVertex(p.key)->setLabel(p.label);
        graph.getVisualizer(p.key)->setColor(p.color);
        graph.getVisualizer(p.key)->setSize(30.0);
        graph.getVisualizer(p.key)->setLocation(p.x, p.y);
    }
    for (const Arrow& a : arrows) {
        const std::string text = a.atGameEnd ? std::string("[game end] ") + a.label : std::string(a.label);
        auto* link = graph.getLinkVisualizer(a.from, a.to);
        link->setLabel(text);
        link->setColor(a.atGameEnd ? "red" : "grey");
        link->setThickness(a.atGameEnd ? 3.0 : 1.5);
    }

    bridges::Bridges bridges(assignment, cred.userId, cred.apiKey);
    bridges.setTitle("Program map");
    bridges.setDescription("How the program works. Boxes are the parts: browser (blue), server "
                           "(orange), game logic (green), LLM (purple), files and outside services "
                           "(gold). Arrows are the messages they pass. Red arrows only happen when "
                           "the game ends.");
    bridges.setElementLabelFlag(true);
    bridges.setLinkLabelFlag(true);
    bridges.setDataStructure(graph);
    bridges.visualize();
    return bridges.getVisualizeURL();
}

// runs all three uploads and collects any errors
inline Links visualizeGame(const GameData& data) {
    Links links;

    Credentials cred;
    if (!loadCredentials(cred)) {
        links.error = "BRIDGES_USER_ID or BRIDGES_API_KEY is not set; visualization skipped.";
        return links;
    }

    auto attempt = [&links](const char* name, std::string& url, std::string (*show)(const Credentials&, int, const GameData&),
                            const Credentials& c, int assignment, const GameData& d) {
        try {
            url = show(c, assignment, d);
        } catch (const std::exception& e) {
            links.error += std::string(name) + " failed: " + e.what() + " ";
        } catch (...) {
            links.error += std::string(name) + " failed. ";
        }
    };

    attempt("DP table", links.dpTable, showDpTable, cred, cred.firstAssignment, data);
    attempt("Recursion tree", links.recursionTree, showRecursionTree, cred, cred.firstAssignment + 1, data);
    attempt("Line chart", links.lineChart, showLineChart, cred, cred.firstAssignment + 2, data);
    attempt("Program map", links.programMap, showProgramMap, cred, cred.firstAssignment + 3, data);

    return links;
}

}

#endif