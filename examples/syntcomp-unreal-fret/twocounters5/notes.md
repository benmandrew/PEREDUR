Lift class: GUARANTEE is g0 & (A -> G1).
G(window_disable_button_up -> X(window_enable_button_up R !button_pressed_up)): continual window_disable_button_up, next (window_disable_button_up -> !button_pressed_up) covers a run of the condition; after its first falling edge, a trigger on each rising edge of its negation gives the release.
G(window_disable_button_down -> X(window_enable_button_down R !button_pressed_down)): continual window_disable_button_down, next (window_disable_button_down -> !button_pressed_down) covers a run of the condition; after its first falling edge, a trigger on each rising edge of its negation gives the release.
Inside the consequent, X X in_range_x is true because G in_range_x is another conjunct of it, so those conditions drop the X X term.
