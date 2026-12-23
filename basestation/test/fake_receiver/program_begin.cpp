// Linked right before the receiver board's program, and program_end.cpp right
// after it: what lies between is the program's own memory (receiver_board.h).
char programDataBegin[1] = {1};
char programBssBegin[1];
