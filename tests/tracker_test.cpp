// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// g++ -std=c++20 -Isrc tests/tracker_test.cpp -o tests && ./tests
#include "storage.hpp"
#include <cstdio>

static int failed = 0;
#define CHECK(x) ((x) ? (void)0 : (void)(printf("%s:%d  %s\n", __FILE__, __LINE__, #x), failed++))

struct Game {
    Tracker tracker;
    ms_t now = 1700000000000;
    int64_t igt = 900000, deaths = 0, runes = 0;
    double hp = 1;
    std::optional<Position> pos;
    std::string place = "m11_00", character = "Tarnished";

    void run(double seconds, std::vector<BossBar> bars = {}) {
        for (int i = 0; i < seconds * 10; i++) {
            now += 100;
            igt += 100;
            Snapshot s;
            s.ok = true;
            s.save = character;
            s.place = place;
            s.hp = hp;
            s.deaths = deaths;
            s.runes = runes;
            s.igt = igt;
            s.bars = bars;
            s.pos = pos;
            tracker.step(s, now);
        }
    }

    void load(double seconds = 4) {
        for (int i = 0; i < seconds * 10; i++) {
            now += 100;
            Snapshot s;
            s.loading = true;
            tracker.step(s, now);
        }
    }

    void die(std::vector<BossBar> bars) {
        hp = 0;
        run(1, bars);
        deaths++;
        run(1, bars);
        load();
        hp = 1;
        run(2);
    }

    const Entry &boss(const std::string &id) { return tracker.data.books[character].bosses[id]; }

    size_t bosses() { return tracker.data.books[character].bosses.size(); }
};

static BossBar bar(const char *id, const char *name, double hp) {
    return {id, name, hp, ""};
}

static void deathsAndWin() {
    Game g;
    g.run(60, {bar("1", "Margit, the Fell Omen", .8)});
    g.die({bar("1", "Margit, the Fell Omen", .6)});
    g.run(30, {bar("1", "Margit, the Fell Omen", .5)});
    g.run(1, {bar("1", "Margit, the Fell Omen", 0)});
    g.runes += 12000;
    g.run(6);
    auto &e = g.boss("0|m11_00|1");
    CHECK(e.beaten);
    CHECK(e.deaths == 1);
    CHECK(std::llabs(e.time - 92000) < 3000);
    CHECK(e.shortName == "Margit");
}

static void longPhaseTransition() {
    Game g;
    g.run(20, {bar("1", "Malenia, Blade of Miquella", .5)});
    g.run(1, {bar("1", "Malenia, Blade of Miquella", 0)});
    g.run(45);
    CHECK(!g.boss("0|m11_00|1").beaten);
    g.run(20, {bar("2", "Malenia, Goddess of Rot", .7)});
    g.run(1, {bar("2", "Malenia, Goddess of Rot", 0)});
    g.runes += 480000;
    g.run(6);
    CHECK(g.bosses() == 1);
    CHECK(g.boss("0|m11_00|1").beaten);
}

static void leaveAndComeBack() {
    Game g;
    g.run(30, {bar("1", "Tree Sentinel", .9)});
    g.run(200);
    g.run(20, {bar("2", "Agheel", .9)});
    g.load();
    g.tracker = Tracker(g.tracker.data); // restarted the next day
    g.now += 86400000;
    g.run(10);
    g.run(10, {bar("1", "Tree Sentinel", .9)});
    CHECK(g.bosses() == 2);
    CHECK(std::llabs(g.boss("0|m11_00|1").time - 40000) < 2000);
}

static void graftedScion() {
    Game g;
    g.place = "m10_01";
    g.run(20, {bar("1", "Grafted Scion", .9)});
    g.place = "m18_00";
    g.run(15);
    CHECK(g.boss("0|m10_01|1").deaths == 1);
    g.run(20);
    CHECK(!g.tracker.card());
}

static void sameNameTwice() {
    Game g;
    g.igt = 5000000;
    g.run(20, {bar("1", "Margit", .9)});
    const int64_t first = g.igt;
    g.load();
    g.igt = 1000;
    g.run(20, {bar("2", "Godrick", .9)});
    g.load();
    g.igt = first;
    g.run(20, {bar("1", "Margit", .8)});
    CHECK(g.tracker.data.books.size() == 2);
    for (auto &[name, book] : g.tracker.data.books) CHECK(book.bosses.size() == 1);
}

static void cardVisibility() {
    Game g;
    const std::vector<BossBar> bars = {bar("1", "Tree Sentinel", .9)};
    auto walk = [&](double from, double to) {
        for (double x = from; from < to ? x <= to : x >= to; x += from < to ? 1 : -1) {
            g.pos = Position{x, 0};
            g.run(.2);
        }
    };
    g.pos = Position{100, 0};
    g.run(10);
    CHECK(!g.tracker.card());
    g.run(10, bars);
    CHECK(g.tracker.card());
    g.run(8); // ran away
    CHECK(g.tracker.card());
    g.run(4);
    CHECK(!g.tracker.card());
    g.run(5, bars);
    CHECK(g.tracker.card() && std::llabs(g.tracker.card()->time - 15000) < 1000);

    // killed, respawns 100 m away and goes back
    g.die(bars);
    walk(0, 50);
    CHECK(g.tracker.card());
    walk(50, 30); // small detour
    CHECK(g.tracker.card());
    walk(30, 95);
    CHECK(g.tracker.card());
    g.run(5, bars);
    CHECK(g.tracker.card() && g.tracker.card()->deaths == 1);

    // killed again, changes his mind halfway
    g.die(bars);
    walk(0, 60);
    CHECK(g.tracker.card());
    walk(60, 10);
    CHECK(!g.tracker.card());
    walk(10, 99); // just passing by, the boss is not attacking
    CHECK(!g.tracker.card());
    g.run(3, bars);
    CHECK(g.tracker.card() && g.tracker.card()->deaths == 2);

    // killed and stays at the grace
    g.die(bars);
    g.pos = Position{0, 0};
    g.run(60);
    CHECK(g.tracker.card());
    g.run(40);
    CHECK(!g.tracker.card());

    // killed, then uses the map
    g.pos = Position{100, 0};
    g.run(5, bars);
    g.die(bars);
    CHECK(g.tracker.card());
    g.load();
    g.run(2);
    CHECK(!g.tracker.card());

    g.tracker = Tracker(g.tracker.data);
    g.run(5);
    CHECK(!g.tracker.card());

    g.run(5, bars);
    g.run(1, {bar("1", "Tree Sentinel", 0)});
    g.run(30); // may be a phase transition
    CHECK(g.tracker.card());
}

static void manualEdits() {
    Game g;
    const std::vector<BossBar> bars = {bar("1", "Tree Sentinel", .9)};
    g.deaths = 20;
    g.run(10, bars);
    g.die(bars);
    CHECK(g.tracker.totalDeaths() == 21);
    g.tracker.adjust("0|m11_00|1", 3, false);
    CHECK(g.boss("0|m11_00|1").deaths == 4 && g.tracker.totalDeaths() == 24);
    for (int i = 0; i < 9; i++) g.tracker.adjust("0|m11_00|1", -1, false); // stops at zero
    CHECK(g.boss("0|m11_00|1").deaths == 0 && g.tracker.totalDeaths() == 20);
    g.run(5, bars);
    g.die(bars);
    CHECK(g.boss("0|m11_00|1").deaths == 1 && g.tracker.totalDeaths() == 21);

    int64_t serial;
    Data copy;
    const std::string text = save::text(g.tracker.data);
    char head[64];
    snprintf(head, sizeof head, "ERBC1 1 %08x\n", save::checksum(text));
    CHECK(save::parse(head + text, serial, copy));
    g.tracker = Tracker(copy); // the edit survives a restart
    g.run(5);
    CHECK(g.tracker.totalDeaths() == 21);
}

static void languageChange() {
    Game g;
    g.run(5, {bar("7", "Pozszywany Potomek", .9)});
    g.run(5, {bar("7", "Pozszywany Potomek", .9), bar("8", "Drugi", .9)});
    g.tracker.rename(
        [](int32_t id) { return id == 7 ? "Grafted Scion, Boss" : "Boss " + std::to_string(id); });
    CHECK(g.boss("0|m11_00|7").label == "Grafted Scion, Boss");
    CHECK(g.boss("0|m11_00|7").shortName == "Grafted Scion");
    CHECK(g.boss("0|m11_00|7").time > 8000);
}

static void damagedFiles() {
    std::map<std::string, std::string> disk;
    save::Storage s;
    s.read = [&](const std::string &n) { return disk[n]; };
    s.write = [&](const std::string &n, const std::string &t) {
        disk[n] = t;
        return true;
    };
    Game g;
    g.run(20, {bar("1", "Margit", .9)});
    CHECK(s.store(g.tracker.data));
    CHECK(s.store(g.tracker.data));
    disk["results_b.txt"].resize(40);
    CHECK(s.open().books["Tarnished"].bosses.size() == 1);
}

int main() {
    deathsAndWin();
    longPhaseTransition();
    leaveAndComeBack();
    graftedScion();
    sameNameTwice();
    cardVisibility();
    manualEdits();
    languageChange();
    damagedFiles();
    printf(failed ? "%d checks failed\n" : "all good\n", failed);
    return failed != 0;
}
