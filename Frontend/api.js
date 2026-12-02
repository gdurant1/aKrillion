const tile = 48;               // same as --tile in style.css
const spriteWidth = 32;       // same as .sprite width in style.css
const stretchLength = 10;     // squares between checkpoints (config.h)

// Timing in milliseconds
const walkMs = 180;
const jumpRiseMs = 150;
const jumpAirMs = 600;       // must stay shorter than JUMP_WINDOW_MS (1000) in config.h
const jumpFallMs = 150;
const jumpOverMs = 350;
const hopMs = 300;
const explosionMs = 500;
const deathFallMs = 1000;
const respawnMs = 800;
const coinPopMs = 900;
const moneyCountMs = 700;

const jumpHeight = 56;        // pixels
const hopHeight = 20;

// keys
const keyForward = "ArrowRight";
const keyUp = "ArrowUp";

// backup lines for llm
const cannedLines = {
    start: ["Welcome, player. Initials logged. The floor is ready when you are.", "New player detected. Please wager responsibly. Or boldly."],
    death: ["Mine detonated. Wager forfeited. The floor has been repaired.", "Explosion logged. Recommended action: wager again."],
    checkpoint: ["Checkpoint reached. No detonations recorded. Impressive.", "Survival confirmed. Shall we test it again?"],
    exit: ["Exit request received. Processing reluctance... complete. Are you sure?", "Leaving now means never knowing what the next stretch held."],
    gameover: ["Balance: zero. The house thanks you for your contribution.", "Funds depleted. The house will remember you fondly. Statistically."]
};

// triggers for the LLM (game over always uses a canned line)
const serverLineEvents = ["start", "death", "checkpoint", "exit"];

const soundFiles = {
    music: "audio/music.mp3",
    death: "audio/death.mp3",
    jump: "audio/jump.mp3",
    explosion: "audio/explosion.mp3",
    checkpoint: "audio/checkpoint.mp3"
};


let elements = {};             // page elements, filled by cacheElements
let state = null;              // latest state from the server
let playerPos = 0;             // square the player stands on
let lastCheckpoint = 0;        // square of the last checkpoint
let cameraX = 0;               // how far the world has scrolled, in pixels
let playerY = 0;               // how high the player is, in pixels
let inputLocked = true;        // true while a dialog or animation is running
let inAir = false;             // true while the player hangs after Up
let airTimer = null;           // timer that lands the player if Forward is not pressed
let airRequests = Promise.resolve(null);   // "up" and "land" requests, sent to the server in order
let exitAsked = false;         // true after the first click on Exit
let busy = false;              // true while a button is waiting for the server
let nextResolver = null;       // finishes waitForNext when Next is clicked
let tweens = [];               // animations that are running
let sounds = {};
let muted = false;


// Shows money as whole dollars, such as $100.
const formatMoney = (dollars) => {
    return "$" + Math.floor(dollars).toLocaleString("en-US");
};

const formatPercent = (odds) => {
    return (odds * 100).toFixed(1) + "%";
};

const sleep = (ms) => {
    return new Promise((resolve) => {
        setTimeout(resolve, ms);
    });
};

const pickRandom = (list) => {
    return list[Math.floor(Math.random() * list.length)];
};

// form is "initials", "wager", "choice", "next" or null. tail is "llm" or "player".
const showDialog = (speaker, text, form, tail) => {
    elements.dialogSpeaker.textContent = speaker;
    elements.dialogText.textContent = text;

    elements.initialsForm.hidden = form !== "initials";
    elements.wagerForm.hidden = form !== "wager";
    elements.choiceForm.hidden = form !== "choice";
    elements.dialogNext.hidden = form !== "next";

    elements.dialog.classList.remove("from-llm");
    elements.dialog.classList.remove("from-player");
    if (tail === "player") {
        elements.dialog.classList.add("from-player");
    } else {
        elements.dialog.classList.add("from-llm");
    }
    elements.dialog.hidden = false;
};

const hideDialog = () => {
    elements.dialog.hidden = true;
};

// Waits until the player clicks Next.
const waitForNext = () => {
    elements.dialogNext.focus();
    return new Promise((resolve) => {
        nextResolver = resolve;
    });
};

const setMoneyText = (dollars) => {
    elements.playerMoney.textContent = formatMoney(dollars);
};

const updateHud = () => {
    if (state === null) {
        elements.playerInitials.textContent = "---";
        setMoneyText(100);
        elements.levelNumber.textContent = "1";
        elements.wagerAmount.textContent = formatMoney(0);
        return;
    }
    elements.playerInitials.textContent = state.initials;
    setMoneyText(state.money);
    elements.levelNumber.textContent = String(state.level);
    elements.wagerAmount.textContent = formatMoney(state.wager);
};

// Counts the money up or down, like the Mario score counter.
const animateMoney = (from, to) => {
    return tween(moneyCountMs, (p) => {
        setMoneyText(from + (to - from) * p);
    }, linear);
};

// Gets the character's line: from the server for some events, otherwise canned.
const getLlmLine = async (event) => {
    let line = "";
    if (serverLineEvents.includes(event)) {
        try {
            line = await api.waitForDialogue();
        } catch (error) {
            line = "";
        }
    }
    if (line === "") {
        line = pickRandom(cannedLines[event]);
    }
    return line;
};

// shows llm line and waits for next.
const showLlm = async (event) => {
    const line = await getLlmLine(event);
    showDialog("HOUSE", line, "next", "llm");
    await waitForNext();
};

// shows error and waits for next
const showError = async (error) => {
    showDialog("HOUSE", error.message, "next", "llm");
    await waitForNext();
    hideDialog();
};

const showResults = (title, score, scores, links) => {
    hideDialog();
    elements.resultsTitle.textContent = title;
    elements.resultsScore.textContent = "Score: " + formatMoney(score);

    elements.scoresList.innerHTML = "";
    for (const entry of scores) {
        const item = document.createElement("li");
        item.textContent = entry.initials + "  " + formatMoney(entry.money);
        elements.scoresList.appendChild(item);
    }

    // BRIDGES links: only the ones that exist
    let anyLink = false;
    const pairs = [
        [elements.bridgesDp, links ? links.dpTable : ""],
        [elements.bridgesTree, links ? links.recursionTree : ""],
        [elements.bridgesChart, links ? links.lineChart : ""]
    ];
    for (const pair of pairs) {
        const link = pair[0];
        const url = pair[1];
        if (url) {
            link.href = url;
            link.hidden = false;
            anyLink = true;
        } else {
            link.hidden = true;
        }
    }
    elements.bridgesLinkLine.hidden = !anyLink;

    elements.results.hidden = false;
    elements.restartButton.focus();
};


// type is "checkpoint" or "crater"
const markers = (index, type) => {
    const marker = document.createElement("div");
    marker.className = "square reveal " + type;
    marker.style.setProperty("--i", index);
    marker.dataset.index = index;
    elements.course.appendChild(marker);
};

// Removes markers that scrolled off behind the player.
const pruneMarkers = () => {
    const markers = elements.course.querySelectorAll(".square");
    for (const marker of markers) {
        if (Number(marker.dataset.index) < playerPos - 3) {
            marker.remove();
        }
    }
};

// removes the crater and flag after death
const clearMarkersAfter = (index) => {
    const markers = elements.course.querySelectorAll(".square");
    for (const marker of markers) {
        if (Number(marker.dataset.index) > index) {
            marker.remove();
        }
    }
};

const clearWorld = () => {
    elements.course.innerHTML = "";
};

// player stays still while univers moves around them,
const setCamera = (x) => {
    cameraX = x;
    // Lines the square under the player up with the middle of the sprite.
    const offset = elements.player.offsetLeft - (tile - spriteWidth) / 2;
    elements.course.style.transform = "translateX(" + (offset - x) + "px)";
    elements.game.style.setProperty("--scroll-x", x + "px");
};

const setPlayerY = (y) => {
    playerY = y;
    elements.player.style.transform = "translateY(" + (-y) + "px)";
};

// Easing functions: p goes from 0 to 1
const linear = (p) => {
    return p;
};

const easeOut = (p) => {
    return 1 - (1 - p) * (1 - p);
};

const easeInOut = (p) => {
    if (p < 0.5) {
        return 2 * p * p;
    }
    return 1 - 2 * (1 - p) * (1 - p);
};

// Runs update(p) every frame for duration ms. Finishes (resolves) when done.
const tween = (duration, update, easing) => {
    return new Promise((resolve) => {
        tweens.push({
            start: performance.now(),
            duration: duration,
            update: update,
            easing: easing || linear,
            resolve: resolve
        });
    });
};

// Advances all tweens once per frame.
const gameLoop = (now) => {
    for (let i = tweens.length - 1; i >= 0; i--) {
        const t = tweens[i];
        let p = 1;
        if (t.duration > 0) {
            p = (now - t.start) / t.duration;
        }
        if (p > 1) {
            p = 1;
        }
        if (p < 0) {
            p = 0;
        }
        t.update(t.easing(p));
        if (p === 1) {
            tweens.splice(i, 1);
            t.resolve();
        }
    }
    requestAnimationFrame(gameLoop);
};

// Plays animation class on the player sprite.
const animatePlayer = async (className, ms) => {
    elements.player.classList.add(className);
    await sleep(ms);
    elements.player.classList.remove(className);
};

// moves camera forward,
const scrollBy = (distance, time) => {
    const from = cameraX;
    return tween(time, (p) => {
        setCamera(from + distance * p);
    }, linear);
};

const walkOneSquare = async () => {
    elements.player.classList.add("walking");
    await scrollBy(tile, walkMs);
    elements.player.classList.remove("walking");
};

// small hop in place
const hopInPlace = () => {
    return tween(hopMs, (p) => {
        setPlayerY(Math.sin(Math.PI * p) * hopHeight);
    }, linear);
};

// stops the timer that holds the player at top of jump.
const cancelAir = () => {
    if (airTimer !== null) {
        clearTimeout(airTimer);
        airTimer = null;
    }
};

// comes back down if player didnt press forward
const landInPlace = async () => {
    cancelAir();
    if (!inAir) {
        return;
    }
    inAir = false;
    const startY = playerY;
    await tween(jumpFallMs, (p) => {
        if (!inAir) {   // stop falling if a new jump starts
            setPlayerY(startY * (1 - p));
        }
    }, linear);
};

// jumps over the square in front and lands on the one after it.
const jumpOver = async () => {
    const startY = playerY;
    const scrolling = scrollBy(tile * 2, jumpOverMs);
    await tween(jumpOverMs, (p) => {
        setPlayerY(startY * (1 - p) + Math.sin(Math.PI * p) * 24);
    }, linear);
    await scrolling;
    setPlayerY(0);
    inAir = false;
};

// explosion annimation
const showExplosion = () => {
    const blast = document.createElement("div");
    blast.className = "explosion";
    elements.game.appendChild(blast);
    setTimeout(() => {
        blast.remove();
    }, explosionMs);

    elements.game.classList.add("shake");
    setTimeout(() => {
        elements.game.classList.remove("shake");
    }, 300);
};

// reveals the mine as a crater and kills player
const explodePlayer = async () => {
    markers(playerPos, "crater");
    playSound("explosion");
    showExplosion();
    elements.player.classList.add("dead");
    await tween(deathFallMs, (p) => {
        // Up first, then down off the bottom of the screen, like Mario.
        setPlayerY(Math.sin(Math.PI * p) * 80 - p * p * 300);
    }, linear);
    elements.player.style.visibility = "hidden";
    playSound("death");
};

// Floating reward text that rises and fades.
const popText = (text) => {
    const pop = document.createElement("div");
    pop.className = "coin-pop";
    pop.textContent = text;
    elements.game.appendChild(pop);
    tween(coinPopMs, (p) => {
        pop.style.transform = "translateY(" + (-40 * p) + "px)";
        pop.style.opacity = String(1 - p);
    }, easeOut).then(() => {
        pop.remove();
    });
};

const bumpLevelNumber = () => {
    elements.levelNumber.classList.remove("bump");
    void elements.levelNumber.offsetWidth;   // restarts the CSS animation
    elements.levelNumber.classList.add("bump");
    setTimeout(() => {
        elements.levelNumber.classList.remove("bump");
    }, 400);
};

// Reward pop, two hops, money counting up, level bump.
const playCheckpoint = async (reward, moneyBefore) => {
    popText("+" + formatMoney(reward));
    playSound("checkpoint");
    await hopInPlace();
    await hopInPlace();
    await animateMoney(moneyBefore, state.money);
    bumpLevelNumber();
};

// moves back to checkpoint
const respawnAtCheckpoint = async () => {
    const from = cameraX;
    const to = lastCheckpoint * tile;
    await tween(respawnMs, (p) => {
        setCamera(from + (to - from) * p);
    }, easeInOut);
    playerPos = lastCheckpoint;
    clearMarkersAfter(lastCheckpoint);

    setPlayerY(0);
    elements.player.classList.remove("dead");
    for (let i = 0; i < 3; i++) {
        elements.player.style.visibility = "visible";
        await sleep(100);
        elements.player.style.visibility = "hidden";
        await sleep(100);
    }
    elements.player.style.visibility = "visible";
};

// Plays the move the server decided, then explodes the player if the server says so.
const playMove = async (result) => {
    if (result.move === "hop") {
        if (!inAir) {
            await hopInPlace();
        }
        return;
    }
    if (result.move === "jump") {
        await jumpOver();
        playerPos = playerPos + 2;
    } else {
        await landInPlace();
        await walkOneSquare();
        playerPos = playerPos + 1;
    }
    pruneMarkers();
    if (result.exploded) {
        await explodePlayer();
    }
};

// ---------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------

const initAudio = () => {
    for (const name in soundFiles) {
        const audio = new Audio(soundFiles[name]);
        audio.preload = "auto";
        // A missing file is skipped quietly.
        audio.addEventListener("error", () => {
            sounds[name] = null;
        });
        sounds[name] = audio;
    }
    if (sounds.music) {
        sounds.music.loop = true;
        sounds.music.volume = 0.5;
    }
};

// Starts the looping music. Call after a click: browsers block sound before that.
const startMusic = () => {
    const music = sounds.music;
    if (!music || !music.paused) {
        return;
    }
    music.play().catch(() => {
        // the browser refused or the file is missing: play on without music
    });
};

const toggleMute = () => {
    muted = !muted;
    for (const name in sounds) {
        if (sounds[name]) {
            sounds[name].muted = muted;
        }
    }
    if (muted) {
        elements.muteButton.textContent = "Unmute";
    } else {
        elements.muteButton.textContent = "Mute";
    }
    elements.muteButton.setAttribute("aria-pressed", String(muted));
    elements.muteButton.blur();   // so the arrow keys go back to the game
};

const playSound = (name) => {
    const sound = sounds[name];
    if (!sound) {
        return;
    }
    sound.currentTime = 0;
    sound.play().catch(() => {
        // ignore: sound is optional
    });
};

// ---------------------------------------------------------------------------
// Game flow
// ---------------------------------------------------------------------------

const promptInitials = () => {
    inputLocked = true;
    elements.results.hidden = true;
    elements.initialsInput.value = "";
    showDialog("HOUSE", "Enter your initials for the high score list.", "initials", "llm");
    elements.initialsInput.focus();
};

const resetPlayer = () => {
    playerPos = 0;
    lastCheckpoint = 0;
    inAir = false;
    cancelAir();
    setPlayerY(0);
    elements.player.classList.remove("dead");
    elements.player.style.visibility = "visible";
};

const startNewGame = async (initials) => {
    if (busy) {
        return;
    }
    busy = true;
    let result = null;
    try {
        result = await api.startGame(initials);
    } catch (error) {
        busy = false;
        showDialog("HOUSE", error.message, "initials", "llm");
        return;
    }
    busy = false;

    state = result.state;
    clearWorld();
    resetPlayer();
    setCamera(0);
    updateHud();
    await showLlm("start");
    promptWager();
};

// Shows the odds and the wager form.
const promptWager = () => {
    inputLocked = true;
    showDialog("HOUSE", "Place your wager. Whole dollars, from $1 to " + formatMoney(state.money) + ".", "wager", "llm");
    elements.oddsValue.textContent = formatPercent(state.odds);
    elements.wagerInput.max = String(state.money);
    elements.wagerInput.value = "";
    elements.wagerInput.focus();
};

const submitWager = async (amount) => {
    if (busy) {
        return;
    }
    amount = Math.floor(amount);
    if (!(amount >= 1 && amount <= state.money)) {
        elements.dialogText.textContent = "Wager a whole number of dollars, from $1 to " + formatMoney(state.money) + ".";
        return;
    }

    busy = true;
    let result = null;
    try {
        result = await api.placeWager(amount);
    } catch (error) {
        busy = false;
        elements.dialogText.textContent = error.message;   // keep the wager form open
        return;
    }
    busy = false;

    state = result.state;
    updateHud();
    markers(state.checkpointPosition + stretchLength, "checkpoint");
    hideDialog();
    inputLocked = false;
};

const promptCheckpointChoice = (text) => {
    inputLocked = true;
    showDialog("HOUSE", text, "choice", "llm");
    elements.continueButton.focus();
};

const onContinueClicked = () => {
    if (busy) {
        return;
    }
    promptWager();
};

// First click: the LLM tries to talk the player out of it. Second click: exit.
const onExitClicked = async () => {
    if (busy) {
        return;
    }
    busy = true;

    if (!exitAsked) {
        exitAsked = true;
        try {
            await api.askToExit();
        } catch (error) {
            // still show a canned line below
        }
        const line = await getLlmLine("exit");
        busy = false;
        promptCheckpointChoice(line);
        return;
    }

    let result = null;
    try {
        result = await api.exitGame();
    } catch (error) {
        busy = false;
        elements.dialogText.textContent = error.message;
        return;
    }
    busy = false;
    showResults("You cashed out", result.score, result.scores, result.bridges);
};

// Sends "up" or "land" after any earlier one, so the server sees them in order.
// A failed request is ignored: Forward then simply walks.
const queueAirStep = (action) => {
    airRequests = airRequests.then(() => {
        return api.takeStep(action).catch(() => {
            return null;
        });
    });
};

// On Up: tell the server, raise the player, and hang in the air.
const startJump = () => {
    inAir = true;
    playSound("jump");
    queueAirStep("up");
    const startY = playerY;
    tween(jumpRiseMs, (p) => {
        if (airTimer !== null) {   // stop rising once Forward is pressed or the player lands
            setPlayerY(startY + (jumpHeight - startY) * p);
        }
    }, easeOut);
    airTimer = setTimeout(() => {
        airTimer = null;
        queueAirStep("land");   // the server closes the jump window too
        landInPlace();
    }, jumpAirMs);
};

// On Forward: ask the server, play the move, then handle the outcome.
const moveForward = async () => {
    inputLocked = true;
    cancelAir();

    let result = null;
    try {
        await airRequests;   // the server must hear about Up (and Land) before Forward
        result = await api.takeStep("forward");
    } catch (error) {
        await landInPlace();
        await showError(error);
        if (error.status === 404) {
            promptInitials();   // the session expired
        } else {
            inputLocked = false;
        }
        return;
    }

    await playMove(result);
    await resolveOutcome(result);
};

const handleAction = (action) => {
    if (inputLocked) {
        return;
    }
    if (action === "up") {
        if (!inAir) {
            startJump();
        }
    } else {
        moveForward();
    }
};

// Chooses what happens next.
const resolveOutcome = async (result) => {
    if (result.outcome === "checkpoint") {
        await handleCheckpoint(result);
    } else if (result.outcome === "died") {
        await handleDeath(result);
    } else if (result.outcome === "gameover") {
        await handleGameOver(result);
    } else {
        state = result.state;
        updateHud();
        inputLocked = false;
    }
};

const handleCheckpoint = async (result) => {
    const moneyBefore = state.money;
    state = result.state;
    lastCheckpoint = state.checkpointPosition;
    updateHud();
    setMoneyText(moneyBefore);   // animateMoney counts it up
    await playCheckpoint(result.reward, moneyBefore);

    exitAsked = false;
    const line = await getLlmLine("checkpoint");
    promptCheckpointChoice(line);
};

// After a death the player may wager again or cash out with what is left.
const handleDeath = async (result) => {
    state = result.state;
    lastCheckpoint = state.checkpointPosition;
    updateHud();
    await showLlm("death");
    hideDialog();
    await respawnAtCheckpoint();

    exitAsked = false;
    promptCheckpointChoice("Balance: " + formatMoney(state.money) + ". Continue to wager again, or Exit to keep it as your score.");
};

const handleGameOver = async (result) => {
    state = result.state;
    updateHud();
    showDialog("HOUSE", pickRandom(cannedLines.gameover), "next", "llm");
    await waitForNext();

    let scores = [];
    try {
        scores = await api.getScores();
    } catch (error) {
        scores = [];
    }
    showResults("Game over", 0, scores, result.bridges);   // score $0, not saved
};

// ---------------------------------------------------------------------------
// Input and start-up
// ---------------------------------------------------------------------------

const onKeyDown = (event) => {
    if (event.repeat || inputLocked) {
        return;
    }
    if (event.key === keyForward) {
        event.preventDefault();
        handleAction("forward");
    } else if (event.key === keyUp) {
        event.preventDefault();
        handleAction("up");
    }
};

// Letters only, upper case, 3 characters.
const sanitizeInitials = (text) => {
    return text.replace(/[^A-Za-z]/g, "").toUpperCase().slice(0, 3);
};

const cacheElements = () => {
    elements = {
        game: document.getElementById("game"),
        playerInitials: document.getElementById("player-initials"),
        playerMoney: document.getElementById("player-money"),
        levelNumber: document.getElementById("level-number"),
        wagerAmount: document.getElementById("wager-amount"),
        muteButton: document.getElementById("mute-button"),
        player: document.getElementById("player"),
        course: document.getElementById("course"),
        dialog: document.getElementById("dialog"),
        dialogSpeaker: document.getElementById("dialog-speaker"),
        dialogText: document.getElementById("dialog-text"),
        initialsForm: document.getElementById("initials-form"),
        initialsInput: document.getElementById("initials-input"),
        wagerForm: document.getElementById("wager-form"),
        oddsValue: document.getElementById("odds-value"),
        wagerInput: document.getElementById("wager-input"),
        allInButton: document.getElementById("all-in-button"),
        choiceForm: document.getElementById("choice-form"),
        continueButton: document.getElementById("continue-button"),
        exitButton: document.getElementById("exit-button"),
        dialogNext: document.getElementById("dialog-next"),
        results: document.getElementById("results"),
        resultsTitle: document.getElementById("results-title"),
        resultsScore: document.getElementById("results-score"),
        scoresList: document.getElementById("scores-list"),
        bridgesLinkLine: document.getElementById("bridges-link-line"),
        bridgesDp: document.getElementById("bridges-dp"),
        bridgesTree: document.getElementById("bridges-tree"),
        bridgesChart: document.getElementById("bridges-chart"),
        restartButton: document.getElementById("restart-button")
    };
};

const bindEvents = () => {
    document.addEventListener("keydown", onKeyDown);

    elements.initialsForm.addEventListener("submit", (event) => {
        event.preventDefault();
        const initials = sanitizeInitials(elements.initialsInput.value);
        startMusic();   // the click on Start lets the browser play sound
        startNewGame(initials);
    });

    elements.wagerForm.addEventListener("submit", (event) => {
        event.preventDefault();
        submitWager(Number(elements.wagerInput.value));
    });

    elements.allInButton.addEventListener("click", () => {
        submitWager(state.money);
    });

    elements.continueButton.addEventListener("click", onContinueClicked);
    elements.exitButton.addEventListener("click", onExitClicked);

    elements.dialogNext.addEventListener("click", () => {
        if (nextResolver !== null) {
            const resolve = nextResolver;
            nextResolver = null;
            resolve();
        }
    });

    elements.restartButton.addEventListener("click", () => {
        api.endSession();
        state = null;
        clearWorld();
        resetPlayer();
        setCamera(0);
        updateHud();
        promptInitials();
    });

    elements.muteButton.addEventListener("click", toggleMute);

    // The player sprite moves on small screens, so line the world up again.
    window.addEventListener("resize", () => {
        setCamera(cameraX);
    });
};

// Runs once when the page loads.
const boot = () => {
    cacheElements();
    initAudio();
    setCamera(0);
    bindEvents();
    updateHud();
    requestAnimationFrame(gameLoop);
    promptInitials();
};

boot();