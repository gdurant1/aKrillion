// bridges_view.h
// Header-only BRIDGES visualization helper for Wager Platformer.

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

namespace bridges_view {

// Recursion tree node; child indices reference recursionTree and must appear after parent (-1 = none).
struct RecursionNode {
    std::string label;
    int left = -1;
    int right = -1;
};

// Input data for generating DP table, recursion tree, and line chart visualizations.
struct GameData {
    std::vector<std::vector<double>> dpTable;
    std::vector<RecursionNode> recursionTree;
    std::vector<int> stretchNumber;
    std::vector<double> survivalProbability;
    std::vector<long long> moneyCents;
};

// Returned visualization URLs and any accumulated error messages.
struct Links {
    std::string dpTable;
    std::string recursionTree;
    std::string lineChart;
    std::string error;
};

// BRIDGES credentials and starting assignment number.
struct Credentials {
    std::string userId;
    std::string apiKey;
    int firstAssignment = 1;
};

// Loads BRIDGES credentials and optional starting assignment from environment variables.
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

// Formats a probability as a percentage string.
inline std::string percentText(double p) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f%%", p * 100.0);
    return buffer;
}

// Maps a probability or negative sentinel to a BRIDGES color name.
inline std::string cellColor(double p) {
    if (p < 0.0) return "lightgray";
    if (p >= 0.66) return "green";
    if (p >= 0.33) return "gold";
    return "red";
}

// Uploads the DP table as a colored 2D array and returns its visualization URL.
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

// Builds and uploads the recursion binary tree and returns its visualization URL.
inline std::string showRecursionTree(const Credentials& cred, int assignment, const GameData& data) {
    if (data.recursionTree.empty()) {
        return "";
    }

    using Node = bridges::datastructure::BinTreeElement<std::string>;

    // Allocate owned nodes in vector storage.
    std::vector<std::unique_ptr<Node>> nodes;
    for (const auto& n : data.recursionTree) {
        nodes.emplace_back(new Node(n.label, n.label));
    }

    // Connect valid forward child pointers while preventing reuse and cycles.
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

// Uploads survival probability and money over stretches as a line chart and returns its URL.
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

// Runs all three visualization uploads without throwing, recording errors in Links::error.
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

    return links;
}

}

#endif