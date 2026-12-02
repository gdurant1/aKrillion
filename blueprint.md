# Blueprint: gameState.h and game.js

Blueprint only, no code. Money is whole dollars everywhere (no cents). Any decimal result is rounded down.

---

## gameState.h (Part 1, header-only)

Holds everything the server remembers about one player's game. The browser never sees the hidden mines.

### Types
- **Phase:** wagering, playing, checkpoint, game over, exited.
- **Action:** forward, up.
- **MoveKind:** walk, hop (Up), jump over (Forward right after Up).
- **Outcome:** continue, checkpoint, died, game over.
- **StepOutcome:** result of one step: valid or error text, move kind, whether the player exploded, outcome, reward paid.
- **HistoryPoint:** level, survival probability, money. One per finished stretch, used by BRIDGES.
- **ScoreEntry:** initials and money.

### Data one game keeps
- Initials, money, current wager, level, position, last checkpoint position, phase.
- Odds of the next stretch.
- The 10 hidden squares of the current stretch (server only).
- Jump state: whether Up was pressed, and when its window ends.
- Final score, history list, random number generator.
- Facts for the LLM: deaths, checkpoints reached, last wager, last odds, last result (won or lost), last profit.

### Functions

**Game lifecycle**
- **startGame(initials):** clean the initials, set money to $100, level 1, position 0, clear all history and LLM facts, then begin the first wager phase.
- **beginWagerPhase():** set phase to wagering, clear the wager and jump state, and get the odds for the current level from the probability code.
- **placeWager(amount):** accept only at the start or at a checkpoint. Reject if below $1, not a whole dollar, or more than the player's money. Otherwise take the money out, store the wager, have the probability code roll all 10 squares, and switch to playing.

**Playing**
- **step(action):** the core rule check. Reject if no stretch is in progress.
  - Up: open a short jump window and report a hop. Nothing is revealed and nothing moves.
  - Forward inside the window: jump over the square in front and land on the next one. Not allowed on the last square before the checkpoint, so it walks instead.
  - Forward otherwise: walk one square.
  - If the landing square has a mine, the player explodes (calls the death function). A jumped-over mine does nothing.
  - If the landing square is the checkpoint, pay out (calls the checkpoint function).
- **stretchIndex():** position within the current stretch (0 to 9).
- **jumpActive():** true if Up was pressed and its window has not run out.

**Checkpoint, death, exit**
- **reachCheckpoint():** pay the reward (wager divided by odds, with the house edge, rounded down to a whole dollar, capped at the money limit). Add it to money, record the last-stretch facts, move the checkpoint, raise the level, set phase to checkpoint, get the new odds, add a history point. Returns the reward.
- **die():** the wager is already taken, so it is lost. Record the last-stretch facts, add a death, put the position back at the last checkpoint, add a history point. If money is $0, set game over; otherwise go back to the wager phase at the same level.
- **exitGame():** allowed at a checkpoint, or right after a death while the player still has money. Save money as the final score and set phase to exited.
- **isGameOver():** true when money is $0.
- **recordHistory():** add the current level, odds and money to the history list.

**Money and odds helpers**
- **clampProbability(p):** never lets the odds fall below the minimum (0.01).
- **computePayout(wager, odds):** wager x (1 - house edge) / odds, rounded down to a whole dollar. Never less than the wager.

**Text helpers (for the server replies)**
- **toString** for phase, square, move kind and outcome.
- **actionFromString:** turns "forward" or "up" into an action, or reports it is invalid.

**High scores**
- **sanitizeInitials:** letters only, upper case, 3 characters maximum, "AAA" if empty.
- **saveScore(initials, money):** add one line to the scores file. Locked so two players finishing at once do not clash.
- **topScores(n):** read the file, sort highest first, return the top n (10).

### Needs from other files
- **probability.h:** survival odds for a level, rolling the 10 squares (the last square never has a mine), the DP table, the recursion tree.
- **config.h:** starting money, minimum wager, stretch length, minimum odds, house edge, money cap, jump window, scores file, number of scores shown.

---

## game.js (Part 3, frontend)

Draws the game, plays animation and sound, and handles the keyboard. It never calls the server directly: every server call goes through api.js. It only displays what the server says.

### Constants and variables
- Sizes and timing: tile, sprite, floor height, stretch length, and the durations of walk, jump, explosion, respawn, coin pop and money count.
- Jump air time must stay shorter than the server's jump window, and both are short, similar to Super Mario.
- Keys: Right arrow is Forward, Up arrow is Up.
- Lines to use when the LLM line is missing, and which events get a server LLM line (start, death, checkpoint, exit attempt).
- Latest server state, the player's position and last checkpoint, camera position, input lock, whether the player is in the air, and the active animations.

### Dialog box and HUD
- **formatMoney(dollars):** shows money as whole dollars, such as $100, with no decimals.
- **sleep(ms):** wait for a time.
- **showDialog(...) / hideDialog():** show or hide the speech bubble, with the speaker, the text, which form to show (initials, wager, choice), and which way the tail points.
- **waitForNext():** wait until the player clicks Next.
- **updateHud():** show initials, money, level and wager.
- **animateMoney(from, to):** count the money up or down, like the Mario score counter.
- **showLlm(event):** get the character's line through api.js and show it. Use a canned line if the line is missing or the call fails, so the game never freezes. Game over always uses a canned line.
- **showResults(title, score, scores, links):** show the end screen with the score, the top 10 list, and the three BRIDGES links (only the ones that exist).

### World and camera
- **markers(index, type):** place a checkpoint flag or a crater on the floor.
- **pruneMarkers():** remove markers that scrolled off behind the player.
- **clearMarkersAfter(index):** after a death, remove the crater and flag of the failed stretch.
- **clearWorld():** remove all markers (new game).
- **setCamera(x):** scroll the world so the player stays in place. The floor is always visible.

### Animation
- **Easing functions:** linear, ease out, ease in-out.
- **tween(duration, update, easing):** run an update every frame for a set time, and finish when done.
- **gameLoop():** advance all tweens once per frame.
- **playerAnim / animatePlayer:** play a one-shot animation on the player sprite.
- **scrollBy(distance, time):** move the camera forward, which makes the player appear to move.
- **walkOneSquare():** walk cycle while the world scrolls one square.
- **hopInPlace():** small hop (Up in place, and the checkpoint celebration).
- **cancelAir():** release the animation holding the player at the top of the jump.
- **landInPlace():** if Forward is not pressed in time, come back down where the player started.
- **jumpOver():** arc over the square in front and land on the one after it.
- **showExplosion():** blast flash, sparks and a short screen shake.
- **explodePlayer():** reveal the mine as a crater, blow the player up and off the screen, like Mario's death.
- **popText(text):** floating reward text that rises and fades.
- **bumpLevelNumber():** pulse the level number.
- **playCheckpoint(reward):** reward pop, two hops, money counting up, level bump.
- **respawnAtCheckpoint():** scroll back to the last checkpoint and blink in.
- **playMove(result):** play the move the server decided (walk, hop or jump), update the position, then explode the player if the server says so.

### Audio (new)
- **initAudio():** load the sounds: background music, death clip, explosion, jump, checkpoint.
- **startMusic():** start the looping music after the player clicks Start, because browsers block sound before the player interacts with the page.
- **toggleMute():** the mute button turns all sound on or off.
- **playSound(name):** play one effect. Jump on Up, explosion when the player explodes, the death clip after the explosion, and the chime at a checkpoint. The death clip is the file the team chooses.

### Game flow
- **promptInitials():** ask for initials (3 letters).
- **startNewGame(initials):** start through api.js, reset the world and HUD, show the opening LLM line, then ask for the first wager. Show the error text if the server cannot be reached.
- **promptWager():** show the odds and the wager form. The wager is whole dollars, $1 up to all the player's money, plus an All in button.
- **submitWager(amount):** send the wager, update the HUD, add the next checkpoint flag, hide the dialog and unlock the keys. Show the error text if rejected.
- **promptCheckpointChoice(text):** show the Continue and Exit buttons.
- **onContinueClicked():** go to the next wager.
- **onExitClicked():** the first click asks the server and shows the LLM trying to talk the player out of it. The second click exits and shows the results screen.
- **startJump():** on Up, tell the server, raise the player, and hang in the air. If Forward is not pressed in time, land in place.
- **moveForward():** on Forward, ask the server, play the move, then handle the outcome. If the server cannot be reached, land and unlock.
- **handleAction(action):** ignore keys while the input is locked, then call the jump or forward function.
- **resolveOutcome(result):** choose what happens next: continue, checkpoint, died or game over.
- **handleCheckpoint(result):** play the reward, show the LLM line, then show Continue or Exit.
- **handleDeath():** update the HUD, show the LLM line, respawn at the last checkpoint, then show Continue or Exit.
- **handleGameOver(result):** show the last LLM line, then the results screen with a score of $0 (not saved) and the BRIDGES links.

### Input and start-up
- **onKeyDown(event):** map Right to Forward and Up to Up. Ignore held-down keys and keys while locked.
- **sanitizeInitials(text):** letters only, upper case, 3 characters.
- **cacheElements():** find and keep the page elements.
- **bindEvents():** connect the keys and the buttons (Start, Wager, All in, Continue, Exit, Next, Play again, Mute).
- **boot():** run once when the page loads: find the elements, set the camera, bind events, start the game loop, ask for initials.

### Notes
- Server replies use these names: move (walk, hop, jump), exploded, outcome (continue, checkpoint, died, gameover), reward, state, scores and bridges. api.js hides the details.
- The wager form and all displayed money must use whole dollars. The server rounds down.