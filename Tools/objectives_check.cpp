// Checks the objectives (Game/Src/Objectives.cpp) without a window, a GPU or the factory: the deliveries that count, the rewards, the order, saving and reading back, and
// a save from a goals.ini that has changed. Exit status 0 when everything is as expected.
#include <cstdio>
#include <map>
#include <string>

#include "Objectives.hpp"

namespace {

int failures = 0;

void check(bool condition, std::string const &what) {
  std::printf("%s  %s\n", condition ? "ok  " : "FAIL", what.c_str());
  if (!condition) {
    ++failures;
  }
}

Goal goal(std::string id, std::vector<RecipeTerm> deliver, std::vector<RecipeTerm> reward = {}) {
  Goal g;
  g.id = std::move(id);
  g.title = g.id;
  g.deliver = std::move(deliver);
  g.reward = std::move(reward);
  return g;
}

std::vector<Goal> standardGoals() {
  return {goal("ingots", {{"ingot", 10}}, {{"ingot", 4}}), goal("gears", {{"gear", 5}, {"wire", 2}}, {{"copper_ingot", 3}, {"ingot", 1}}),
          goal("plant", {{"circuit", 3}})};
}

} // namespace

int main() {
  // The first objective is up; an item it does not ask for does nothing to it.
  {
    Objectives objectives;
    std::map<std::string, unsigned> rewards;
    objectives.setRewardHandler([&](std::string const &item, unsigned count) { rewards[item] += count; });
    objectives.setGoals(standardGoals());
    check(objectives.getActive() && objectives.getActive()->id == "ingots", "the first objective is up");
    objectives.deliver("gear", 3);
    check(objectives.update() == 0 && objectives.getDone() == 0, "an item it does not ask for does not finish it");
    objectives.deliver("ingot", 9);
    check(objectives.update() == 0, "nine of ten is not done");
    objectives.deliver("ingot");
    check(objectives.update() == 1 && objectives.getDone() == 1, "the tenth finishes it");
    check(rewards["ingot"] == 4 && rewards.size() == 1, "its reward was given once");
    check(objectives.getActive() && objectives.getActive()->id == "gears", "the next is up");
    check(objectives.getFinishedSerial() == 1 && objectives.getLastFinished() && objectives.getLastFinished()->id == "ingots", "the finished one is known (for the notice)");
    // The three gears from before count: totals since the world began.
    objectives.deliver("gear", 2);
    objectives.deliver("wire", 1);
    check(objectives.update() == 0, "a term that is short holds the objective back");
    objectives.deliver("wire", 1);
    check(objectives.update() == 1 && rewards["copper_ingot"] == 3 && rewards["ingot"] == 5, "both terms done: the reward of the second");
    objectives.deliver("circuit", 10);
    check(objectives.update() == 1 && objectives.getActive() == nullptr && objectives.getDone() == 3, "the last one is done: nothing is up");
    check(objectives.getDelivered("ingot") == 10 && objectives.getDelivered("nothing") == 0, "the counts are kept");
  }

  // Everything delivered before: several objectives are finished by one update, in order.
  {
    Objectives objectives;
    objectives.setGoals(standardGoals());
    objectives.deliver("ingot", 100);
    objectives.deliver("gear", 100);
    objectives.deliver("wire", 100);
    objectives.deliver("circuit", 100);
    check(objectives.update() == 3 && objectives.getActive() == nullptr, "what was delivered before counts: all three at once");
  }

  // Saved and read back; the objectives that are done are held by name.
  {
    Objectives a;
    a.setGoals(standardGoals());
    a.deliver("ingot", 12);
    a.deliver("gear", 2);
    a.update();
    BinaryWriter out;
    a.write(out);
    std::vector<uint8_t> bytes = out.takeBytes();

    Objectives b;
    b.setGoals(standardGoals());
    BinaryReader in(bytes);
    b.read(in, Objectives::SAVE_VERSION);
    check(b.getDone() == 1 && b.getDelivered("ingot") == 12 && b.getDelivered("gear") == 2, "read back: one done, the counts");
    check(b.getActive() && b.getActive()->id == "gears", "read back: the second is up");

    // The file has changed: a new objective in front, the old ones after it.
    Objectives c;
    std::vector<Goal> changed = standardGoals();
    changed.insert(changed.begin(), goal("tutorial", {{"ore_chunk", 1}}));
    c.setGoals(changed);
    BinaryReader again(bytes);
    c.read(again, Objectives::SAVE_VERSION);
    check(c.getDone() == 0 && c.getActive() && c.getActive()->id == "tutorial", "a new first objective holds the rest back, as it does while playing");

    // And a world that has none of it (an old save, a new world).
    b.clear();
    check(b.getDone() == 0 && b.getDelivered("ingot") == 0, "cleared");

    // Damage is an error, and changes nothing.
    std::vector<uint8_t> cut(bytes.begin(), bytes.begin() + 6);
    Objectives d;
    d.setGoals(standardGoals());
    d.deliver("ingot", 5);
    bool threw = false;
    try {
      BinaryReader broken(cut);
      d.read(broken, Objectives::SAVE_VERSION);
    } catch (std::exception const &) {
      threw = true;
    }
    check(threw && d.getDelivered("ingot") == 5, "cut short data throws and changes nothing");
    threw = false;
    try {
      BinaryReader wrong(bytes);
      d.read(wrong, 99);
    } catch (std::exception const &) {
      threw = true;
    }
    check(threw, "an unknown version throws");
  }

  std::printf("%s\n", failures == 0 ? "all checks passed" : "SOME CHECKS FAILED");
  return failures == 0 ? 0 : 1;
}
