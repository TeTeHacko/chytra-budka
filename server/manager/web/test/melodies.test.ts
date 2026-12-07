import { test } from "node:test";
import assert from "node:assert/strict";
import { bankMatches, noteCount, normalize, saveProblem } from "../src/melodies.ts";

const bank = [
  { id: 1, name: "Gran Vals — Tárrega", notes: "1319:214" },
  { id: 2, name: "Beep", notes: "440:200" },
];

test("saveProblem: a name, valid notes, and no duplicate (case-insensitive)", () => {
  assert.equal(saveProblem("Ding", "440:200, 660:200", bank), null);
  assert.equal(saveProblem("  ", "440:200", bank), "name");
  assert.equal(saveProblem("x".repeat(41), "440:200", bank), "name");
  assert.equal(saveProblem("Ding", "440", bank), "notes");
  assert.equal(saveProblem("Ding", "", bank), "notes");
  assert.equal(saveProblem("beep", "440:200", bank), "dup");
});

test("at most 40 notes", () => {
  const ok = Array(40).fill("440:100").join(",");
  assert.equal(saveProblem("a", ok, []), null);
  assert.equal(saveProblem("a", ok + ",440:100", []), "notes");
  assert.equal(noteCount(ok), 40);
  assert.equal(noteCount(""), 0);
  assert.equal(normalize(" 1:2 , 3:4 "), "1:2,3:4");
});

test("bankMatches filters by name, all when empty", () => {
  assert.equal(bankMatches(bank, "").length, 2);
  assert.deepEqual(bankMatches(bank, "VALS").map((m) => m.id), [1]);
});
