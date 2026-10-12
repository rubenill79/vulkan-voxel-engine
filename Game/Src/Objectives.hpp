#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "Engine/BinaryIO.hpp"
#include "MachineSpec.hpp"

/**
 * @brief One objective: items to deliver to a depot, and what is given for it (see Objectives).
 */
struct Goal {
  /** @brief What it is called in goals.ini (not shown). */
  std::string id;
  /** @brief The short name shown. */
  std::string title;
  /** @brief A sentence or two about it. */
  std::string text;
  /** @brief The items that have to have come to depots (a count each, the item's model id). */
  std::vector<RecipeTerm> deliver;
  /** @brief The items the player is given when it is done. */
  std::vector<RecipeTerm> reward;
};

/**
 * @brief Something to build toward: a list of objectives, done one after the other, that ask for items delivered to a depot (a chest that uses up what comes to it and
 * tells the factory's deliveries here) and give items back that pay for the next machines when building is not free.
 *
 * The counts are totals since the world began (an item that was delivered before its objective came up counts), kept by the item's model id so that a world still loads
 * when the models change. The class knows nothing of the factory, the inventory or the window: the delivery comes in through deliver(), the reward goes out through a
 * handler, and what the window shows is read from it (see ObjectivesWindow).
 */
class Objectives {
public:
  /** @brief The version of the format write() makes (the save section's version). */
  static constexpr uint32_t SAVE_VERSION = 1;

  /** @brief Replace the objectives (what was done is kept as it is: the counts, and how many objectives are done, up to the new list's length). */
  void setGoals(std::vector<Goal> newGoals);

  /** @brief How the reward reaches the player: called with an item's model id and a count. */
  void setRewardHandler(std::function<void(std::string const &item, unsigned count)> handler) { giveReward = std::move(handler); }

  /** @brief An item came to a depot. */
  void deliver(std::string const &item, unsigned count = 1);

  /**
   * @brief Finish the objective that is up if everything it asks for has come (and the next if that is done too): give the reward. Call it now and then (each frame).
   * @return How many objectives were finished.
   */
  std::size_t update();

  /** @brief All the objectives, in order. */
  std::vector<Goal> const &getGoals() const { return goals; }

  /** @brief How many objectives are done (the one at this place is the one up, if there is one). */
  std::size_t getDone() const { return done; }

  /** @brief The objective that is up, or null when all are done (or there are none). */
  Goal const *getActive() const { return done < goals.size() ? &goals[done] : nullptr; }

  /** @brief How many of an item have come to depots since the world began. */
  uint32_t getDelivered(std::string const &item) const;

  /** @brief A number that grows each time an objective is finished (a window shows a notice when it changes). */
  uint32_t getFinishedSerial() const { return finishedSerial; }

  /** @brief The objective that was finished last, or null. */
  Goal const *getLastFinished() const { return lastFinished < goals.size() ? &goals[lastFinished] : nullptr; }

  /** @brief Forget everything that was done (a new world). */
  void clear();

  /** @brief Write how many are done and the counts. */
  void write(BinaryWriter &out) const;

  /**
   * @brief Replace what was done by what was written.
   * @throws std::runtime_error If the data is cut short or the version is not known; nothing has changed then.
   */
  void read(BinaryReader &in, uint32_t version);

private:
  std::vector<Goal> goals;
  std::size_t done = 0;
  std::map<std::string, uint32_t> delivered;
  std::function<void(std::string const &, unsigned)> giveReward;
  uint32_t finishedSerial = 0;
  std::size_t lastFinished = SIZE_MAX;
};
