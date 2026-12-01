#pragma once
#include <windows.h>

namespace fc2vr::presentation {

// A release chooses the only key the next owner can acquire. When D3D11 times
// out on key 1 we must finish that handoff before D3D10 can reclaim key 0.
class KeyedTexture {
    enum class State { AwaitGame, Game, AwaitCompositor, Compositor, Invalid };
    State state = State::AwaitGame;
    HRESULT lastError = S_OK;

    HRESULT Advance(HRESULT result, State next) {
        if (result == S_OK) state = next;
        else if (result != WAIT_TIMEOUT) { state = State::Invalid; lastError = result; }
        return result;
    }

public:
    bool GameOwned() const { return state == State::Game; }
    bool CompositorOwned() const { return state == State::Compositor; }

    template<class Mutex> HRESULT TakeGame(Mutex* game, DWORD timeout) {
        if (state == State::Game) return S_OK;
        if (state != State::AwaitGame) return state == State::Invalid ? lastError : E_PENDING;
        return Advance(game->AcquireSync(0, timeout), State::Game);
    }
    template<class Mutex> HRESULT ReleaseGame(Mutex* game) {
        if (state != State::Game) return state == State::Invalid ? lastError : E_PENDING;
        return Advance(game->ReleaseSync(1), State::AwaitCompositor);
    }
    template<class Mutex> HRESULT TakeCompositor(Mutex* compositor, DWORD timeout) {
        if (state == State::Compositor) return S_OK;
        if (state != State::AwaitCompositor) return state == State::Invalid ? lastError : E_PENDING;
        return Advance(compositor->AcquireSync(1, timeout), State::Compositor);
    }
    template<class Mutex> HRESULT ReturnToGame(Mutex* compositor, DWORD timeout) {
        if (state == State::AwaitCompositor) {
            const HRESULT result = TakeCompositor(compositor, timeout);
            if (result != S_OK) return result;
        }
        if (state == State::Compositor) return Advance(compositor->ReleaseSync(0), State::AwaitGame);
        return state == State::Invalid ? lastError : S_OK;
    }
};
}
