Lift class: GUARANTEE is g0 & (A -> G1).
G(button_up_disable -> X(button_up_enable R !button_pressed_up)): continual button_up_disable, next (button_up_disable -> !button_pressed_up) covers a run of the condition; after its first falling edge, a trigger on each rising edge of its negation gives the release.
G(button_down_disable -> X(button_down_enable R !button_pressed_down)): continual button_down_disable, next (button_down_disable -> !button_pressed_down) covers a run of the condition; after its first falling edge, a trigger on each rising edge of its negation gives the release.
