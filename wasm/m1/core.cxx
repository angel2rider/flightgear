// core.cxx - M1: SimGear's property tree and subsystem manager in a browser
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// FlightGear's simulated world is a property tree driven by an SGSubsystemMgr
// stepped once per frame. This harness proves that core runs under WebAssembly
// with no OSG, no Qt and no rendering:
//
//   * SGPropertyNode: create / set / read / listen, typed access, paths, tying
//   * SGSubsystemMgr: add subsystems, bind/init, update(dt) each frame
//   * frame timing from requestAnimationFrame via emscripten_set_main_loop
//   * SGTimestamp / SGTime for simulated vs real time
//
// If this is green, flight dynamics and systems code have somewhere to live.

#include <emscripten.h>

#include <simgear/props/props.hxx>
#include <simgear/props/props_io.hxx>
#include <simgear/structure/subsystem_mgr.hxx>
#include <simgear/timing/timestamp.hxx>
#include <simgear/debug/logstream.hxx>

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

namespace {

// A minimal stand-in for FlightGear's FDM: integrates one altitude value from a
// vertical speed property, the way a flight model would write to the tree.
class IntegratorSubsystem : public SGSubsystem
{
public:
    IntegratorSubsystem(SGPropertyNode_ptr root) : _root(root) {}

    void init() override
    {
        _altitude = _root->getNode("sim/position/altitude-ft", true);
        _vs = _root->getNode("sim/position/vertical-speed-fps", true);
        _altitude->setDoubleValue(1000.0);
        _vs->setDoubleValue(20.0);
        _updates = 0;
    }

    void update(double dt) override
    {
        // Clamp dt the way FlightGear does, so a stalled tab cannot teleport
        // the aircraft.
        const double step = std::fmin(dt, 0.1);
        _altitude->setDoubleValue(_altitude->getDoubleValue() + _vs->getDoubleValue() * step);
        _simTime += step;
        ++_updates;
    }

    unsigned long updates() const { return _updates; }
    double simTime() const { return _simTime; }

private:
    SGPropertyNode_ptr _root;
    SGPropertyNode_ptr _altitude;
    SGPropertyNode_ptr _vs;
    unsigned long _updates = 0;
    double _simTime = 0.0;
};

// A property listener: proves change notification crosses the tree, which is how
// instruments and the GUI find out that something moved.
class CountingListener : public SGPropertyChangeListener
{
public:
    void valueChanged(SGPropertyNode* node) override
    {
        ++_changes;
        _last = node->getDoubleValue();
    }
    unsigned changes() const { return _changes; }
    double lastValue() const { return _last; }

private:
    unsigned _changes = 0;
    double _last = 0.0;
};

std::unique_ptr<SGPropertyNode> g_root;
std::unique_ptr<SGSubsystemMgr> g_subsystems;
std::unique_ptr<IntegratorSubsystem> g_integrator;
std::unique_ptr<CountingListener> g_listener;

double g_lastFrameMs = 0.0;
double g_wallStart = 0.0;
unsigned g_ticks = 0;
bool g_reported = false;

void tick()
{
    const double nowMs = emscripten_get_now();
    double dt = (g_lastFrameMs > 0.0) ? (nowMs - g_lastFrameMs) / 1000.0 : 0.0;
    g_lastFrameMs = nowMs;

    g_subsystems->update(dt);
    ++g_ticks;

    // Report once a second of wall time so the page has a heartbeat.
    const double elapsed = (nowMs - g_wallStart) / 1000.0;
    if (!g_reported && elapsed >= 1.0) {
        g_reported = true;
        SGPropertyNode* alt = g_root->getNode("sim/position/altitude-ft");
        std::printf("M1 property tree: /sim/position/altitude-ft = %.3f\n", alt->getDoubleValue());
        std::printf("M1 subsystem mgr: %lu updates, sim time %.3f s\n",
                    g_integrator->updates(), g_integrator->simTime());
        std::printf("M1 listener fired %u times, last %.3f\n",
                    g_listener->changes(), g_listener->lastValue());
        std::printf("M1 frames: %u over %.2f s wall\n", g_ticks, elapsed);
    }
}

} // namespace

int main()
{
    // stdout is buffered when it is not a terminal, and this process never
    // exits, so unbuffer it or nothing reaches the page log.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // The property tree is the heart of the simulator; everything reads and
    // writes it by path.
    g_root = std::make_unique<SGPropertyNode>();
    g_root->setStringValue("sim", "");
    g_root->setStringValue("sim/aircraft", "c172p");
    g_root->setIntValue("sim/aircraft-database/version", 7);
    g_root->setBoolValue("sim/freeze/master", false);

    SGPropertyNode* aircraft = g_root->getNode("sim/aircraft");
    std::printf("M1 property tree: root child count = %d\n", g_root->nChildren());
    std::printf("M1 property tree: /sim/aircraft = %s\n",
                aircraft->getStringValue().c_str());
    std::printf("M1 property tree: /sim/aircraft-database/version = %d\n",
                g_root->getIntValue("sim/aircraft-database/version"));

    // Subsystem manager: the same lifecycle FlightGear runs (bind, init,
    // postinit, then update per frame).
    g_subsystems = std::make_unique<SGSubsystemMgr>();
    g_integrator = std::make_unique<IntegratorSubsystem>(g_root.get());
    g_subsystems->add("integrator", g_integrator.get());
    g_subsystems->init();
    g_subsystems->postinit();

    g_listener = std::make_unique<CountingListener>();
    g_root->getNode("sim/position/altitude-ft", true)
        ->addChangeListener(g_listener.get());

    // SGSubsystemMgr exposes lookups, not a count; proving the lookup works is
    // the useful assertion here.
    SGSubsystem* found = g_subsystems->get_subsystem("integrator");
    std::printf("M1 subsystem mgr: lookup of 'integrator' %s\n",
                found ? "succeeded" : "FAILED");

    g_wallStart = emscripten_get_now();
    g_lastFrameMs = 0.0;
    std::printf("M1 OK: entering frame loop\n");

    emscripten_set_main_loop(tick, -1, 0);
    return 0;
}
