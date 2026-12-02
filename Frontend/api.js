const api = (function () {
    const SERVER_URL = "";

    const REQUEST_TIMEOUT_MS = 20000;
    const DIALOGUE_POLL_MS = 400;
    const DIALOGUE_MAX_WAIT_MS = 5000;

    let sessionId = null;

    class ApiError extends Error {
        constructor(message, status) {
            super(message);
            this.name = "ApiError";
            this.status = status;
        }
    }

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

    // gives game.js the same link shape every time
    function normalizeBridges(raw) {
        if (raw === null || raw === undefined) {
            return null;
        }
        return {
            dpTable: raw.dpTable || "",
            recursionTree: raw.recursionTree || "",
            lineChart: raw.lineChart || "",
            programMap: raw.programMap || ""
        };
    }

    function wait(ms) {
        return new Promise(function (resolve) {
            setTimeout(resolve, ms);
        });
    }

    // starts a game and returns the session id and state
    async function startGame(initials) {
        const result = await post("/start", { initials: initials });
        sessionId = result.sessionId;
        return result;
    }

    // places a wager in whole dollars
    async function placeWager(wager) {
        return post("/wager", {
            sessionId: requireSession(),
            wager: wager
        });
    }

    // sends forward, up or land and returns the result; ends the session on game over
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

    // asks once for the house line; empty if not ready
    async function pollDialogue() {
        const result = await post("/dialogue", { sessionId: requireSession() });
        return result.line || "";
    }

    // polls for the house line until it arrives or times out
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

    // first exit click: lets the house try to change the player's mind
    async function askToExit() {
        return post("/exit", { sessionId: requireSession(), confirmed: false });
    }

    // exits the game, returns the score, and ends the session
    async function exitGame() {
        const result = await post("/exit", { sessionId: requireSession() });
        result.bridges = normalizeBridges(result.bridges);
        sessionId = null;
        return result;
    }

    // returns the high score list
    async function getScores() {
        const result = await request("GET", "/scores");
        return result.scores || [];
    }

    // clears the session so the next game starts clean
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