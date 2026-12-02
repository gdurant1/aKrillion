# Wager Platformer

A web-based, Mario-style side-scrolling game where the player wagers money on every stretch of the course. A C++ backend calculates the probability of surviving each stretch, and an LLM character tries to convince the player to keep playing.

## Game Design

### Goal
Finish with as much money as possible. The player's money at exit is their score, and the player tries to beat the top score on the high score list. The game has no finish line.

### Rules
- The player starts with **$100**.
- The player makes a **wager at the start and at every checkpoint**. The **minimum wager is $1**, and the player may go **all-in** (wager their entire balance).
- Before each wager the player is shown the **odds**, which are the probability of surviving the next stretch (odds *for*, not odds *against*; wins against a total).
- After the wager, the server **rolls all 10 squares** of the stretch. The player then moves forward with the **arrow keys**, like a Mario game, and the server checks each square as the player lands on it.
- Every square looks like safe floor, but some have a **hidden mine** under them. There are no blocks and no pits.

| Square | What happens |
|--------|--------------|
| Safe floor | Player stands on it and can keep going |
| Mine | Hidden under the floor. It explodes when the player is on it, and the player dies |

- **Checkpoints:** every **10 spaces**. At each checkpoint the player receives their reward and makes a new wager with new odds.
- **Reward:** calculated like a casino, from the wager and the odds (see Payout below).
- **Death:** the player loses the money they bet and restarts from the last checkpoint. If they die before reaching the first checkpoint, they restart from the start.
- **Game over:** the player runs out of money (less than the $1 minimum wager).
- **Exit:** the player can exit at a checkpoint, or right after a death if they still have at least the $1 minimum wager. Their money becomes their score on the high score list.
- **Initials:** the player can enter their initials at the start of the game, for the high score list.
- **LLM character:** talks to the player and tries to convince them to continue playing.

### Controls and Visibility
- The floor is always visible, but the **mines under it are hidden**.
- A mine only explodes when the player is **on** it. It is revealed only when the player steps on it, with an explosion animation.
- **Forward:** moves ahead one square.
- **Up:** the player jumps in place. While still in the air (a short window), pressing Forward jumps over the square in front and lands on the square after it.
- Jumping is unlimited and free. Jumping over a square skips any mine under it. Landing on a mine explodes.
- The checkpoint square cannot be jumped over, and it never has a mine.
- If Forward is not pressed in time, the player lands where they started.

### Payout
Fair payout based on the survival probability `p`, with one optional house-edge constant:

```
payout = wager * (1 - edge) / p
profit = payout - wager
```

`edge` is a single constant in `config.h`. Setting it to 0 gives the fair payout.

### Undecided
- **Jump window.** How long the player stays in the air after Up, waiting for Forward. It should be short, similar to Super Mario. The exact time is not set yet (`JUMP_WINDOW_MS` in `config.h`, and `JUMP_AIR_MS` in `game.js`, which must stay shorter).
- **Mine after a jump.** Landing on a mine currently explodes, the same as walking onto one.
- **How the odds are calculated.** Decided by the team member writing the probability code, including whether jumping over squares should change them. Jumping is unlimited, so a player who always jumps lands on only 5 of the 10 squares (the last is always the checkpoint).

## Technical Design

### Stack
- **Frontend:** HTML, CSS, JavaScript (canvas)
- **Backend:** C++ (HTTP server)
- **LLM:** hosted Anthropic API (model set in `config.h`, currently `claude-haiku-5-5`), called from the C++ backend so the API key is never exposed in the browser
- **Visualization:** BRIDGES (C++), required for the assignment; used to visualize the data structures and algorithm results

### Where the course concepts are used
- **Recursion:** a square's probability is defined in terms of earlier squares (for example, a mine is less likely right after a mine).
- **Dynamic programming:** results of those recursive calculations are cached so each square is computed only once, and the survival probability of a stretch is built from them.
- **LLM call:** the backend sends the game state and computed probabilities to the LLM and returns the character's dialogue.
- **BRIDGES:** visualizes the data structures and algorithm results behind the recursion and DP, once the game ends.

### Data Flow
1. `Frontend/game.js` sends user input and game state to the C++ server through `api.js`, which holds all the `fetch` calls.
2. `main.cpp` passes the state to `probability.h` and gets the survival odds back, which are shown before the wager. `probability.h` and `gameState.h` also keep the DP table, recursion results, and a history of survival probability and money in memory for the whole game.
3. After the wager, the server rolls all 10 squares of the stretch and stores them. The browser never receives mine positions, only whether the player exploded, so players cannot read the mines ahead of time.
4. `main.cpp` updates money, position, and checkpoint through `gameState.h`.
5. On key moments, `main.cpp` passes the state and probabilities to `llm_client.h`.
6. The server returns the result and dialogue to the browser, which displays them.
7. When the player exits or the game is over, `main.cpp` passes the saved data to `bridgesView.h` for visualization, and saves the score.

The browser talks to one server only. Probability and LLM are modules inside that server, not separate programs. Money, wager, and square outcomes live on the server so players cannot edit them in the browser.

### File Layout

```
aKrillion/
├── README.md
├── blueprint.md
├── .gitignore            # keeps scores.txt and build output out of Git
├── .devcontainer/
│   ├── devcontainer.json # Codespace setup: tools, port 8080, recommended secrets
│   └── setup.sh          # installs libraries, downloads BRIDGES, builds the server
├── Frontend/
│   ├── index.html        # page structure, canvas, speech bubble
│   ├── style.css         # layout and styling
│   ├── game.js           # game loop, movement, drawing, keyboard input
│   ├── api.js            # all fetch calls to the C++ server
│   └── audio/            # music.mp3, death.mp3, jump.mp3, explosion.mp3, checkpoint.mp3
└── backend/
    ├── CMakeLists.txt    # CMake build file
    ├── build.sh          # one-command build (finds BRIDGES if installed)
    ├── main.cpp          # HTTP server and routes
    ├── probability.h     # recursion + dynamic programming (header-only)
    ├── bridgesView.h     # BRIDGES visualization (header-only, inline functions)
    ├── gameState.h       # money, wager, position, checkpoint, state updates, payout, game-over check (header-only, inline functions)
    ├── llm_client.h      # prompt building and LLM API call (header-only, inline functions)
    ├── config.h          # API key loading, model name, port, house edge
    └── third_party/      # httplib.h and json.hpp
```

### Planned Routes

| Route | Purpose |
|-------|---------|
| `/start` | Begin a game with $100 and return the first odds |
| `/wager` | Submit a wager; the server rolls the 10-square stretch |
| `/step` | Forward, or Up then Forward to jump; returns whether the player exploded, the outcome, and the new state. On game over, also triggers BRIDGES |
| `/dialogue` | Get LLM character dialogue |
| `/exit` | Exit at a checkpoint (or right after a death), save the score, and trigger BRIDGES |
| `/scores` | Get the high score list |

### LLM Triggers
The LLM is called on key moments rather than every step:
- Before a wager
- After a death
- At a checkpoint (including when the exit option appears)
- When the player is ahead
- When the player tries to exit

Character: **HOUSE**, a deadpan, robotic AI that talks like a system readout but wants the player to stay. It replies in 1-2 short sentences, may quote the real odds and balance, and makes one attempt to talk a player out of exiting without threats or guilt.

Design notes: call the LLM asynchronously so the game never freezes, keep canned fallback lines in case the call fails, keep a short conversation history for consistency, and limit calls per player.

### Implementation Notes
- Store money as whole cents (integers) and round payouts to a cent so totals never drift.
- Set a minimum survival probability (for example, 0.01) so a very unlikely stretch cannot produce a huge payout.
- Cap the player's money at $1 trillion (`MAX_MONEY_CENTS`), so the total cannot overflow and stays exact in the browser.
- The game rules are constants in `config.h` (starting money, minimum wager, stretch length, jump window, money cap, scores file).
- The header-only files (`llm_client.h`, `bridgesView.h`) mark their functions `inline` so including them from more than one file does not cause duplicate-definition errors.
- Include the BRIDGES header only where it is needed, because it is large and slows compilation of every file that includes it.

### High Scores
- Scores are saved on the server, not in the browser, so players cannot edit them and everyone shares one list.
- Use a small file such as `scores.txt`, with one line per score: initials and money in cents (for example `AAA 125050`). Sort on read to build the top list.
- The score is saved when the player exits (at a checkpoint or right after a death). A game over (not enough money for the $1 minimum wager) is not saved, so the list does not fill with zeros.
- Validate initials on the server: letters only, 3 characters maximum, no spaces.
- Protect writes with a `std::mutex` so two players finishing at once do not corrupt the file.
- Add `scores.txt` to `.gitignore` so the team does not commit it.

## BRIDGES Visualization

[BRIDGES](https://bridgesuncc.github.io/index.html) is a library for visualizing data structures and algorithms, with C++, Java, and Python versions. Using BRIDGES is required for the assignment. It is used to visualize the data structures and algorithm results from the C++ backend, while the HTML/CSS/JavaScript game stays as the player-facing game.

### What to visualize
The BRIDGES page lists arrays (including 2D), trees, and line charts, which map onto the game as follows:

| Game data | BRIDGES visual |
|-----------|----------------|
| DP table of cached probabilities | 2D array |
| Recursion behind a square's probability | Binary tree |
| Survival probability and the player's money over time | Line chart |

### When it runs
- BRIDGES is called **only when the player exits or the game is over** (not enough money for the $1 minimum wager). Wagers, steps, deaths that leave enough money for another wager, and checkpoints never touch BRIDGES, so it adds no delay during play.
- During the game, `probability.h` and `gameState.h` keep the DP table, recursion results, and a history of `(stretch number, survival probability, money)` in memory. This data is reset on `/start`.
- `main.cpp` calls `bridgesView.h` from two places: the `/exit` handler and the game-over branch of `/step`.
- The upload runs on a separate thread (or after the response is sent) so the final screen and high score list appear immediately.
- If the upload fails (no internet, bad key), the error is caught and the visualization is skipped. The game never fails because of BRIDGES.
- The BRIDGES links (DP table, recursion tree, line chart) are returned in the `/exit` or game-over response, and the results screen shows them so the player or grader can open them.

### Where it fits
- Module: `bridgesView.h` in `backend/` (header-only), so the visualization code stays out of the probability logic.
- The game's design, routes, and data flow otherwise do not change.

### Requirements to confirm
BRIDGES needs an account, an API key, and an internet connection from the machine that runs the C++ code. Check the BRIDGES documentation for the exact setup steps before building this. Also confirm with the instructor that visualizing at the end of the game meets the assignment requirements.

## Team Split

The work is split among three team members: two parts for the backend and a third for the frontend.

### Part 1: Probability and Game State
**Files:** `probability.h`, `gameState.h` (header-only)

- Calculate the probability of a mine, and the survival probability of a 10-square stretch, using recursion and dynamic programming.
- Track the game state: money, wager, position, checkpoint, payout, and the game-over check.
- Keep the DP table, recursion results, and probability/money history in memory for the whole game, for BRIDGES.
- Provides the game state and the computed probabilities that Part 2 uses for dialogue.

### Part 2: LLM Client
**Files:** `llm_client.h`

- Build the prompt from the game state and probabilities, call the LLM API, and return the character's dialogue text.
- Call the LLM asynchronously, keep canned fallback lines, keep a short conversation history, and limit calls per player (see LLM Triggers above).

### Part 3: Frontend
**Files:** `Frontend/index.html`, `Frontend/style.css`, `Frontend/game.js`, `api.js`, `Frontend/audio/` (`music.mp3`, `death.mp3`)

- Draw the game and handle the game loop, character movement, and keyboard input.
- Show the speech bubble for the LLM character, and take the player's wager and initials.
- Talk to the C++ server through `api.js`, which holds all the `fetch` calls. `Frontend/game.js` only calls its functions.
- Play the background music (`audio/music.mp3`) in a loop during the game, and the death sound (`audio/death.mp3`) when `/step` returns `exploded: true`.
- Start the music after the player clicks Start, because browsers block audio until the player interacts with the page. Add a mute button.
- Use music that the team made or that is royalty-free with a license that allows it. Keep the files small so the repository stays light. The C++ server serves the `audio/` folder with the rest of the frontend.
- Completed by the third team member.

### Not Yet Assigned

**`main.cpp`**
- Starts the HTTP server and defines the routes: `/start`, `/wager`, `/step`, `/dialogue`, `/exit`, and `/scores`.
- Connects the parts: passes the state to `probability.h`, updates money and position through `gameState.h`, calls `llm_client.h` on key moments, saves scores, and calls `bridgesView.h` when the player exits or the game is over.
- It touches all three parts of the team split, so whoever owns it needs to coordinate closely with the other two backend members and the frontend member.

**`config.h`**
- Holds the settings: how the API key is loaded, the model name, the port, the house-edge constant (0 gives the fair payout), and the game rules (starting money, minimum wager, stretch length, jump window, money cap).

**`CMakeLists.txt`** and **`build.sh`**
- The build files that compile the backend. `build.sh` is the quick way; CMake works too.

**`bridgesView.h`**
- The BRIDGES visualization module (header-only). It receives the saved data structures and results from `probability.h` and `gameState.h`, such as the DP table, the recursion tree, and the survival probability and money over time, and sends them to BRIDGES when the game ends.

### Where It Runs
The game will run on a GitHub Codespace or on a local server.