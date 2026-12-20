#pragma once

#include "input/devicestate.hpp"
#include "input/gameaction.hpp"
#include "input/inputbinding.hpp"
#include "input/inputcontext.hpp"
#include "input/inputsnapshot.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace sponge::input {

// Maps raw device state to game actions: the bindings of each context, the
// key overrides stored in Settings, and the rules that turn a press into one
// action.
class ActionMap {
public:
    // Default bindings, with the key overrides from Settings on top.
    void buildDefaultBindings();

    // Writes the actions and the active device for this frame into snapshot.
    // Main thread only.
    void resolve(const DeviceState& state, InputSnapshot& snapshot);

    void setActiveContext(InputContext ctx);

    // Primary keyboard binding for an action, or 0 when it has none.
    int getPrimaryKey(GameAction action) const;

    // The next key pressed replaces the primary keyboard binding of action in
    // every context that binds it, and is swallowed so it does not also fire
    // the action; Escape cancels. Applied on the main thread in resolve().
    void requestRebind(const GameAction action) {
        rebindAction.store(+action, std::memory_order_release);
    }

    bool isRebinding() const {
        return rebindAction.load(std::memory_order_acquire) >= 0;
    }

    // Drops every stored key override; applied on the main thread in
    // resolve().
    void requestResetBindings() {
        pendingResetBindings.store(true, std::memory_order_release);
    }

private:
    // Context latch: Menu always overrides Gameplay even when set from
    // concurrent threads. Gameplay (0) is the reset value each frame;
    // any layer calling setActiveContext(Menu) stores 1 — last Menu write
    // wins and a Gameplay write never clears a pending Menu.
    std::atomic<uint8_t> pendingContext{ 0 };
    InputContext         resolvedContext{ InputContext::Gameplay };

    // GameAction awaiting a new key, or -1 when idle. Written by menu layers
    // on the render thread, consumed on the main thread.
    std::atomic<int>  rebindAction{ -1 };
    std::atomic<bool> pendingResetBindings{ false };

    // [0] = Gameplay bindings, [1] = Menu bindings
    std::array<BindingMap, 2> bindingMaps;

    // How long the gamepad keeps the device after its last input. The driver's
    // aliased key lands a little behind the button, and without the grace it
    // would claim the device and fire the action a second time. Wall clock,
    // not frames: with vsync off the loop runs fast enough that a frame count
    // expires before the alias arrives.
    static constexpr std::chrono::milliseconds gamepadGrace{ 250 };
    std::chrono::steady_clock::time_point      lastGamepadInput{};

    // How long an action must stay released before a new press counts. The
    // gamepad button bounces: it reports a second down/up 3-6ms after the
    // real release, which lands as a fresh edge and fires the action twice.
    // Well under the ~100ms of a deliberate second press.
    static constexpr std::chrono::milliseconds releaseDebounce{ 50 };

    // One action per press, held until the action has been released for the
    // debounce above.
    std::array<bool, +GameAction::Count> actionLatched{};
    std::array<std::chrono::steady_clock::time_point, +GameAction::Count>
        lastHeld{};

    void applyBindingOverrides();
    void setPrimaryKey(GameAction action, int rawCode);

    // True while a rebind is pending, in which case no actions resolve.
    bool captureRebind(const DeviceState& state);
    void resetBindings();

    void updateActiveDevice(const DeviceState& state, InputSnapshot& snapshot);
    void resolveActions(const DeviceState& state, InputSnapshot& snapshot);

    struct BindingState {
        bool  held   = false;
        bool  active = false;
        float axis   = 0.f;
    };
    static BindingState evaluateBinding(const InputBinding&  binding,
                                        const DeviceState&   state,
                                        const InputSnapshot& snapshot);
    void                latchAction(size_t action, InputSnapshot& snapshot);
};

}  // namespace sponge::input
