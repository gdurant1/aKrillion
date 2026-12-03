const tile = 48;
const spriteWidth = 32;
const stretchLength = 10;

const walkMs = 180;
const jumpRiseMs = 150;
const jumpAirMs = 500;
const jumpFallMs = 150;
const jumpOverMs = 350;
const hopMs = 300;
const explosionMs = 500;
const deathFallMs = 1000;
const respawnMs = 800;
const coinPopMs = 900;
const moneyCountMs = 700;

const jumpHeight = 56;
const hopHeight = 20;

const keyForward = "ArrowRight";
const keyUp = "ArrowUp";

const cannedLines = {
    start: ["Welcome, player. Initials logged. The floor is ready when you are.", "New player detected. Please wager responsibly. Or boldly."],
    death: ["Mine detonated. Wager forfeited. The floor has been repaired.", "Explosion logged. Recommended action: wager again."],
    checkpoint: ["Checkpoint reached. No detonations recorded. Impressive.", "Survival confirmed. Shall we test it again?"],
    exit: ["Exit request received. Processing reluctance... complete. Are you sure?", "Leaving now means never knowing what the next stretch held."],
    gameover: ["Balance: zero. The house thanks you for your contribution.", "Funds depleted. The house will remember you fondly. Statistically."]
};

const serverLineEvents = ["start", "death", "checkpoint", "exit"];

const soundFiles = {
    music: "audio/music.mp3",
    death: "audio/death.mp3",
    jump: "audio/jump.mp3",
    explosion: "audio/explosion.mp3",
    checkpoint: "audio/checkpoint.mp3"
};

let elements = {};
let state = null;
let playerPos = 0;
let lastCheckpoint = 0;
let cameraX = 0;
let playerY = 0;
let inputLocked = true;
let inAir = false;
let airTimer = null;
let airRequests = Promise.resolve(null);
let busy = false;
let nextResolver = null;
let tweens = [];
let sounds = {};
let muted = false;

// formats money as whole dollars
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

// shows the dialog with the given form and tail
const showDialog = (speaker, text, form, tail) => {
    elements.dialogSpeaker.textContent = speaker;
    elements.dialogText.textContent = text;

    elements.initialsForm.hidden = form !== "initials";
    elements.wagerForm.hidden = form !== "wager";
    elements.choiceForm.hidden = form !== "choice";
    elements.confirmForm.hidden = form !== "confirm";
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

// waits until the player clicks next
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

// counts the money up or down
const animateMoney = (from, to) => {
    return tween(moneyCountMs, (p) => {
        setMoneyText(from + (to - from) * p);
    }, linear);
};

// gets the house line from the server, or a canned one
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

// shows the house line and waits for next
const showLlm = async (event) => {
    const line = await getLlmLine(event);
    showDialog("HOUSE", line, "next", "llm");
    await waitForNext();
};

// shows an error and waits for next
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

    let anyLink = false;
    const pairs = [
        [elements.bridgesDp, links ? links.dpTable : ""],
        [elements.bridgesTree, links ? links.recursionTree : ""],
        [elements.bridgesChart, links ? links.lineChart : ""],
        [elements.bridgesMap, links ? links.programMap : ""]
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

// adds a checkpoint or crater marker
const markers = (index, type) => {
    const marker = document.createElement("div");
    marker.className = "square reveal " + type;
    marker.style.setProperty("--i", index);
    marker.dataset.index = index;
    elements.course.appendChild(marker);
};

// removes markers behind the player
const pruneMarkers = () => {
    const markers = elements.course.querySelectorAll(".square");
    for (const marker of markers) {
        if (Number(marker.dataset.index) < playerPos - 3) {
            marker.remove();
        }
    }
};

// removes markers past a square after a death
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

// scrolls the world while the player stays still
const setCamera = (x) => {
    cameraX = x;
    const offset = elements.player.offsetLeft - (tile - spriteWidth) / 2;
    elements.course.style.transform = "translateX(" + (offset - x) + "px)";
    elements.game.style.setProperty("--scroll-x", x + "px");
};

const setPlayerY = (y) => {
    playerY = y;
    elements.player.style.transform = "translateY(" + (-y) + "px)";
};

// easing functions: p goes from 0 to 1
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

// runs update(p) every frame and resolves when done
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

// advances all tweens once per frame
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

// plays an animation class on the player
const animatePlayer = async (className, ms) => {
    elements.player.classList.add(className);
    await sleep(ms);
    elements.player.classList.remove(className);
};

// moves the camera forward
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

// stops the timer that holds the player in the air
const cancelAir = () => {
    if (airTimer !== null) {
        clearTimeout(airTimer);
        airTimer = null;
    }
};

// brings the player down if forward was not pressed
const landInPlace = async () => {
    cancelAir();
    if (!inAir) {
        return;
    }
    inAir = false;
    const startY = playerY;
    await tween(jumpFallMs, (p) => {
        if (!inAir) {
            setPlayerY(startY * (1 - p));
        }
    }, linear);
};

// jumps over one square and lands on the next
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

// plays the explosion and screen shake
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

// shows the crater and kills the player
const explodePlayer = async () => {
    markers(playerPos, "crater");
    playSound("explosion");
    showExplosion();
    elements.player.classList.add("dead");
    await tween(deathFallMs, (p) => {
        setPlayerY(Math.sin(Math.PI * p) * 80 - p * p * 300);
    }, linear);
    elements.player.style.visibility = "hidden";
    playSound("death");
};

// shows reward text that rises and fades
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
    void elements.levelNumber.offsetWidth;
    elements.levelNumber.classList.add("bump");
    setTimeout(() => {
        elements.levelNumber.classList.remove("bump");
    }, 400);
};

// plays the checkpoint reward animation
const playCheckpoint = async (reward, moneyBefore) => {
    popText("+" + formatMoney(reward));
    playSound("checkpoint");
    await hopInPlace();
    await hopInPlace();
    await animateMoney(moneyBefore, state.money);
    bumpLevelNumber();
};

// moves the player back to the last checkpoint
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

// plays the server's move, then the explosion if any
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

const initAudio = () => {
    for (const name in soundFiles) {
        const audio = new Audio(soundFiles[name]);
        audio.preload = "auto";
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

// starts the music (needs a click first)
const startMusic = () => {
    const music = sounds.music;
    if (!music || !music.paused) {
        return;
    }
    music.play().catch(() => {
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
    elements.muteButton.blur();
};

const playSound = (name) => {
    const sound = sounds[name];
    if (!sound) {
        return;
    }
    sound.currentTime = 0;
    sound.play().catch(() => {
    });
};

const stopSound = (name) => {
    const sound = sounds[name];
    if (!sound) {
        return;
    }
    sound.pause();
    sound.currentTime = 0;
};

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

// shows the odds and the wager form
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
        elements.dialogText.textContent = error.message;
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

const onExitClicked = async () => {
    if (busy) {
        return;
    }
    busy = true;
    try {
        await api.askToExit();
    } catch (error) {
    }
    const line = await getLlmLine("exit");
    busy = false;
    inputLocked = true;
    showDialog("HOUSE", line, "confirm", "llm");
    elements.noButton.focus();
};

const onExitYesClicked = async () => {
    if (busy) {
        return;
    }
    busy = true;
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

const onExitNoClicked = () => {
    if (busy) {
        return;
    }
    promptWager();
};

// sends up or land to the server in order
const queueAirStep = (action) => {
    airRequests = airRequests.then(() => {
        return api.takeStep(action).catch(() => {
            return null;
        });
    });
};

// starts a jump and holds the player in the air
const startJump = () => {
    inAir = true;
    playSound("jump");
    queueAirStep("up");
    const startY = playerY;
    tween(jumpRiseMs, (p) => {
        if (airTimer !== null) {
            setPlayerY(startY + (jumpHeight - startY) * p);
        }
    }, easeOut);
    airTimer = setTimeout(() => {
        airTimer = null;
        queueAirStep("land");
        landInPlace();
    }, jumpAirMs);
};

// asks the server to move, plays it, and handles the outcome
const moveForward = async () => {
    inputLocked = true;
    cancelAir();

    let result = null;
    try {
        await airRequests;
        result = await api.takeStep("forward");
    } catch (error) {
        await landInPlace();
        await showError(error);
        if (error.status === 404) {
            promptInitials();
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

// decides what happens after a move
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
    setMoneyText(moneyBefore);
    await playCheckpoint(result.reward, moneyBefore);

    const line = await getLlmLine("checkpoint");
    promptCheckpointChoice(line);
};

// respawns the player, then offers continue or exit
const handleDeath = async (result) => {
    state = result.state;
    lastCheckpoint = state.checkpointPosition;
    updateHud();
    await showLlm("death");
    hideDialog();
    await respawnAtCheckpoint();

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
    showResults("Game over", 0, scores, result.bridges);
};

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

// keeps up to 3 letters, upper-cased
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
        confirmForm: document.getElementById("confirm-form"),
        yesButton: document.getElementById("yes-button"),
        noButton: document.getElementById("no-button"),
        dialogNext: document.getElementById("dialog-next"),
        results: document.getElementById("results"),
        resultsTitle: document.getElementById("results-title"),
        resultsScore: document.getElementById("results-score"),
        scoresList: document.getElementById("scores-list"),
        bridgesLinkLine: document.getElementById("bridges-link-line"),
        bridgesDp: document.getElementById("bridges-dp"),
        bridgesTree: document.getElementById("bridges-tree"),
        bridgesChart: document.getElementById("bridges-chart"),
        bridgesMap: document.getElementById("bridges-map"),
        restartButton: document.getElementById("restart-button")
    };
};

const bindEvents = () => {
    document.addEventListener("keydown", onKeyDown);

    elements.initialsForm.addEventListener("submit", (event) => {
        event.preventDefault();
        const initials = sanitizeInitials(elements.initialsInput.value);
        startMusic();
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
    elements.yesButton.addEventListener("click", onExitYesClicked);
    elements.noButton.addEventListener("click", onExitNoClicked);

    elements.dialogNext.addEventListener("click", () => {
        if (nextResolver !== null) {
            const resolve = nextResolver;
            nextResolver = null;
            resolve();
        }
    });

    elements.restartButton.addEventListener("click", () => {
        stopSound("death");
        api.endSession();
        state = null;
        clearWorld();
        resetPlayer();
        setCamera(0);
        updateHud();
        promptInitials();
    });

    elements.muteButton.addEventListener("click", toggleMute);

    window.addEventListener("resize", () => {
        setCamera(cameraX);
    });
};

// sets up the page once it loads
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