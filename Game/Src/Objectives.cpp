#include "Objectives.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace {

// More than any world has: a saved count of objectives or of items that is above this is damage.
constexpr uint32_t MAX_SAVED = 100000;

} // namespace

void Objectives::setGoals(std::vector<Goal> newGoals) {
  goals = std::move(newGoals);
  done = std::min(done, goals.size());
  lastFinished = SIZE_MAX;
}

void Objectives::deliver(std::string const &item, unsigned count) {
  uint32_t &total = delivered[item];
  total = static_cast<uint32_t>(std::min<uint64_t>(uint64_t{total} + count, UINT32_MAX));
}

uint32_t Objectives::getDelivered(std::string const &item) const {
  auto found = delivered.find(item);
  return found == delivered.end() ? 0 : found->second;
}

std::size_t Objectives::update() {
  std::size_t finished = 0;
  while (done < goals.size()) {
    Goal const &goal = goals[done];
    bool complete = true;
    for (RecipeTerm const &term : goal.deliver) {
      if (getDelivered(term.item) < term.count) {
        complete = false;
        break;
      }
    }
    if (!complete) {
      break;
    }
    if (giveReward) {
      for (RecipeTerm const &term : goal.reward) {
        giveReward(term.item, term.count);
      }
    }
    lastFinished = done;
    ++done;
    ++finishedSerial;
    ++finished;
  }
  return finished;
}

void Objectives::clear() {
  done = 0;
  delivered.clear();
  lastFinished = SIZE_MAX;
}

void Objectives::write(BinaryWriter &out) const {
  // The objectives that are done, by name (the file may gain, lose or reorder some), and the counts, by the items' model ids.
  out.writeU32(static_cast<uint32_t>(done));
  for (std::size_t i = 0; i < done && i < goals.size(); ++i) {
    out.writeString(goals[i].id);
  }
  out.writeU32(static_cast<uint32_t>(delivered.size()));
  for (auto const &[item, count] : delivered) {
    out.writeString(item);
    out.writeU32(count);
  }
}

void Objectives::read(BinaryReader &in, uint32_t version) {
  if (version != SAVE_VERSION) {
    throw std::runtime_error("the saved objectives have an unknown format!");
  }
  // Everything is read before anything is changed.
  std::set<std::string> finished;
  uint32_t const doneCount = in.readU32();
  if (doneCount > MAX_SAVED) {
    throw std::runtime_error("the saved objectives are damaged (too many done)");
  }
  for (uint32_t i = 0; i < doneCount; ++i) {
    finished.insert(in.readString());
  }
  std::map<std::string, uint32_t> loaded;
  uint32_t const itemCount = in.readU32();
  if (itemCount > MAX_SAVED) {
    throw std::runtime_error("the saved objectives are damaged (too many items)");
  }
  for (uint32_t i = 0; i < itemCount; ++i) {
    std::string item = in.readString();
    uint32_t const count = in.readU32();
    if (count > 0) {
      loaded[std::move(item)] = count;
    }
  }
  delivered = std::move(loaded);
  // The ones that are done, from the first on (an objective that was not done holds back the ones after it, as it does while playing).
  done = 0;
  while (done < goals.size() && finished.contains(goals[done].id)) {
    ++done;
  }
  lastFinished = SIZE_MAX;
}
