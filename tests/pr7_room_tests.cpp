// Существующий тест участника команды сохранён без переименования.
#define main ProvidedRoomTests
#include "pr7_room_tests"
#undef main

int main() {
    if (ProvidedRoomTests() != 0) return 1;
    try {
        Pr7Room solo;
        solo.Join(100);
        prediction::Input end{1, 1, prediction::Action::EndTurn, 0, 0};
        Check(solo.Input(100, end), "solo end turn processed");
        Check(solo.World().activePlayer == 0 && solo.World().units[0].ap == 3,
              "absent player's turn is skipped");
        prediction::Input step{2, solo.World().turn, prediction::Action::Step, 0, 1};
        Check(solo.Input(100, step) && solo.Result(0) == prediction::Result::Accepted,
              "remaining player can continue after end turn");
        std::cout << "PASS solo turn continuation\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
