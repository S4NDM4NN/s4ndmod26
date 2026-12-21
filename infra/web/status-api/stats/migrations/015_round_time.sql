-- A stopwatch round's time: round 1's row holds the time it set (what the attackers took, or the full limit when the defenders held),
-- round 2's the same time, as the one to beat.  0 when the game did not say.  A row can now exist with no winner (a draw).
ALTER TABLE game_rounds ADD COLUMN time_ms int NOT NULL DEFAULT 0;
