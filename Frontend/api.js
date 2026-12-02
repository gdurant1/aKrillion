const api = (function () {
    // Empty = same address as the page. If the game page and the server are on
    // different addresses (for example a forwarded Codespaces port), put the
    // full server address here, such as "https://example-8080.app.github.dev".
    const SERVER_URL = "";

    const REQUEST_TIMEOUT_MS = 20000;   // exit and game over wait up to 10 s for BRIDGES
    const DIALOGUE_POLL_MS = 400;
    const DIALOGUE_MAX_WAIT_MS = 5000;

    let sessionId = null;

    // -----------------------------------------------------------------------
    // Errors
    // -----------------------------------------------------------------------

    // Thrown for any failed request so game.js can catch one kind of error.
    class ApiError extends Error {
        constructor(message, status) {
            super(message);
            this.name = "ApiError";
            this.status = status;
        }
    }

    // -----------------------------------------------------------------------
    // Low-level request helpers (nothing outside this file uses these)
    // -----------------------------------------------------------------------

    async function request(method, route, data) {
        const controller = new AbortController();
        const timer = setTimeout(function () {
            controller.abort();
        }, REQUEST_TIMEOUT_MS);

        const options = {
            method: method,
            headers: { "Content-Type": "application/json" },
            signal: controller.signal
        };
        if (data !== undefined) {
            options.body = JSON.stringify(data);
        }

        let response;
        try {
            response = await fetch(SERVER_URL + route, options);
        } catch (error) {
            if (error.name === "AbortError") {
                throw new ApiError("The server took too long to answer.", 0);
            }
            throw new ApiError("Could not reach the server.", 0);
        } finally {
            clearTimeout(timer);
        }

        let body = null;
        try {
            body = await response.json();
        } catch (error) {
            body = null;
        }

        if (!response.ok) {
            let message = "Server error on " + route + " (" + response.status + ").";
            if (body !== null && typeof body.error === "string") {
                message = body.error;
            }
            throw new ApiError(message, response.status);
        }
        if (body === null) {
            throw new ApiError("The server sent an unreadable answer.", response.status);
        }
        return body;
    }

    function post(route, data) {
        return request("POST", route, data);
    }

    function requireSession() {
        if (sessionId === null) {
            throw new ApiError("No game in progress. Call startGame first.", 0);
        }
        return sessionId;
    }

    // Always hand game.js the same shape, whatever the server left out.
    function normalizeBridges(raw) {
        if (raw === null || raw === undefined) {
            return null;
        }
        return {
            dpTable: raw.dpTable || "",
            recursionTree: raw.recursionTree || "",
            lineChart: raw.lineChart || ""
        };
    }

    function wait(ms) {
        return new Promise(function (resolve) {
            setTimeout(resolve, ms);
        });
    }

    // -----------------------------------------------------------------------
    // Public functions (one per server route)
    // -----------------------------------------------------------------------

    // Begin a game. Returns { sessionId, state }.
    async function startGame(initials) {
        const result = await post("/start", { initials: initials });
        sessionId = result.sessionId;
        return result;
    }

    // Place a wager in whole dollars. Returns { state }.
    async function placeWager(wager) {
        return post("/wager", {
            sessionId: requireSession(),
            wager: wager
        });
    }

    // Move. action is "forward" or "up".
    // Returns { move, exploded, outcome, reward, state, bridges }.
    // When the game is over the session ends on this side too.
    async function takeStep(action) {
        const result = await post("/step", {
            sessionId: requireSession(),
            action: action
        });
        if (result.outcome === "gameover") {
            result.bridges = normalizeBridges(result.bridges);
            sessionId = null;
        }
        return result;
    }

    // Ask once for the LLM character's line. Returns "" if it is not ready.
    async function pollDialogue() {
        const result = await post("/dialogue", { sessionId: requireSession() });
        return result.line || "";
    }

    // Keep asking until a line arrives or the wait runs out. Returns "" on
    // timeout, and the game should carry on without dialogue. The server sends
    // a canned line itself if the LLM fails, so "" is rare.
    async function waitForDialogue() {
        const deadline = Date.now() + DIALOGUE_MAX_WAIT_MS;
        while (Date.now() < deadline) {
            const line = await pollDialogue();
            if (line !== "") {
                return line;
            }
            await wait(DIALOGUE_POLL_MS);
        }
        return "";
    }

    // First click on Exit: lets the LLM character try to change the player's
    // mind. The player stays in the game. Fetch the line with waitForDialogue.
    async function askToExit() {
        return post("/exit", { sessionId: requireSession(), confirmed: false });
    }

    // Exit at a checkpoint. Returns { exited, score, scores, bridges } and
    // ends the session on this side.
    async function exitGame() {
        const result = await post("/exit", { sessionId: requireSession() });
        result.bridges = normalizeBridges(result.bridges);
        sessionId = null;
        return result;
    }

    // High score list. Works without a game in progress.
    async function getScores() {
        const result = await request("GET", "/scores");
        return result.scores || [];
    }

    // Call after a game over so the next startGame begins clean.
    function endSession() {
        sessionId = null;
    }

    return {
        ApiError: ApiError,
        startGame: startGame,
        placeWager: placeWager,
        takeStep: takeStep,
        pollDialogue: pollDialogue,
        waitForDialogue: waitForDialogue,
        askToExit: askToExit,
        exitGame: exitGame,
        getScores: getScores,
        endSession: endSession
    };
})();