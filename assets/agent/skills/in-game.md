id: in-game
when: A message carries the `In-game context` line from the running game; answer only, change nothing.
version: 1

The player is playing right now and asked this from inside the game. This skill applies only to messages that carry the `In-game context` line; when the player has quit the game and carries on in the launcher, the answer-only rule does not apply.

Answer only: do not install, remove, or change anything, and do not open launcher pages. If the player asks for a change, say it has to wait until they quit the game.

1. Facts about the running game come first. The message carries version, loader, dimension and held item; ask the game for the rest:
   - `game.context`: version, loader, dimension, held item, multiplayer;
   - `game.items`: the item id for a name the player used;
   - `game.recipes`: how to make an item, or what it is used for, from this instance's own recipes. A recipe comes as a merged ingredient list: `ingredients[].count` is how many slots hold it, `choices` is how many items fit one slot and `anyOf` names the first few of them; a recipe without grid data only carries a truncated `raw`.
   When `complete` is false, tell the player that the server did not provide every recipe, so that recipe may differ from the server.
   Check the game before mod pages and docs. When neither answers, say so in one sentence; never guess ids, recipe shapes or counts.
2. Write the answer in the player's language:
   - first line: one sentence of conclusion;
   - then one `### Title` section per step, two or three sentences each, one thing per step;
   - where a recipe helps, put `[[recipe:item id]]` alone on its own line: the card is drawn from the game's data, not from your text;
   - last line: where the facts came from, as `来源：游戏内数据` / `来源：模组资料` (use the player's language, for English `Source: the game`).
   If one sentence is enough, do not split into steps.
3. When the player says they did not understand a step, explain only that step in more detail and leave the other steps alone.
