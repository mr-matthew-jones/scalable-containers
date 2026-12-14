// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// A tiny game world: entities that spawn and die every frame, and pointers between them.
//
// A ship sits at the bottom of the screen. Rocks fall from the top, and the ship fires homing
// missiles at them. Every entity lives in one hive, and entities refer to each other with plain
// pointers: the game keeps a pointer to the ship, and each missile points at its rock.
//
// Why a hive? A std::vector would move its elements when it grows or when one is erased from
// the middle, and every pointer into it would dangle. A std::list keeps elements in place but
// allocates each one separately and scatters them through memory. A hive does both jobs: an
// element never moves while it lives, erasing leaves a free slot that the next insert reuses,
// and iteration runs through contiguous blocks, skipping the free slots.
//
// A pointer is only valid while its element lives, so the one rule to follow is: before an
// entity is erased, clear every pointer to it.
#include "hive/hive.hpp"
#include <cmath>
#include <cstdio>
#include <random>

using namespace mmj::containers;

enum class Kind { ship, rock, missile };

struct Entity {
    Kind kind;
    float x, y;              // position; the screen is 100 x 100, y pointing up
    float vx, vy;            // velocity per frame
    Entity* target = nullptr;   // a missile's rock
    bool targeted = false;   // a rock that a missile is already after
    bool alive = true;
};

int main() {
    hive<Entity, hive_layout::bitmap> world;
    std::mt19937 rng(42);

    Entity* ship = &*world.insert({Kind::ship, 50, 0, 0, 0});   // a handle that lasts all game
    int spawned = 0, destroyed = 0, landed = 0;
    std::size_t peak = 0;

    for (int frame = 0; frame < 5000; ++frame) {
        // Spawn: every 2nd frame a rock at the top of the screen, and every 3rd frame a missile
        // at the lowest rock that no missile is after yet. New entities go into the slots that
        // dead ones left.
        if (frame % 2 == 0) {
            world.insert({Kind::rock, float(rng() % 100), 100, 0, -0.2f - float(rng() % 100) / 200});
            ++spawned;
        }
        if (frame % 3 == 0) {
            Entity* lowest = nullptr;
            for (Entity& e : world)
                if (e.kind == Kind::rock && !e.targeted && (!lowest || e.y < lowest->y)) lowest = &e;
            if (lowest) {
                lowest->targeted = true;
                world.insert({Kind::missile, ship->x, ship->y, 0, 0, lowest});
            }
        }

        // Move: rocks fall, missiles steer towards their rock. for_each(world, f) visits every
        // entity, block by block; f may change entities but not insert or erase them.
        for_each(world, [](Entity& e) {
            if (e.kind == Kind::missile && e.target) {
                const float dx = e.target->x - e.x, dy = e.target->y - e.y;
                const float d = std::hypot(dx, dy);
                if (d < 3) {                                  // a hit: both are destroyed
                    e.alive = e.target->alive = false;
                    return;
                }
                e.vx = 3 * dx / d;                            // full speed towards the rock
                e.vy = 3 * dy / d;
            }
            e.x += e.vx;
            e.y += e.vy;
            if (e.kind != Kind::ship && (e.y < 0 || e.y > 120 || e.x < -20 || e.x > 120))
                e.alive = false;                              // landed or flew away
        });

        // Count the results, and clear the pointers to entities about to be erased: a missile
        // whose rock is gone flies straight on until it leaves the screen.
        for (Entity& e : world) {
            if (e.kind == Kind::rock && !e.alive) (e.y < 0 ? landed : destroyed) += 1;
            if (e.target && !e.target->alive) e.target = nullptr;
        }

        // Erase the dead. Their slots are reused by the next frame's spawns.
        erase_if(world, [](const Entity& e) { return !e.alive; });
        peak = std::max(peak, world.size());
    }

    // The ship was never moved by all that inserting and erasing: its pointer still works.
    int rocks = 0;
    for (const Entity& e : world) rocks += e.kind == Kind::rock;
    std::printf("after 5000 frames: %d rocks spawned, %d destroyed, %d landed, %d still falling\n",
                spawned, destroyed, landed, rocks);
    std::printf("%zu entities now, at most %zu at once, room for %zu: freed slots were reused\n",
                world.size(), peak, world.capacity());
    std::printf("the ship is still at (%g, %g)\n", ship->x, ship->y);

    // Game over: the ship leaves, erased through its handle. get_iterator() turns the pointer
    // back into an iterator in constant time.
    world.erase(world.get_iterator(ship));
    ship = nullptr;

    // The known answer: every rock is accounted for. (This example is also a test.)
    const bool ok = spawned == destroyed + landed + rocks && destroyed > 0;
    std::printf("%s\n", ok ? "every rock accounted for" : "wrong: rocks lost");
    return ok ? 0 : 1;
}
