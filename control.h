#ifndef CONTROL_H
#define CONTROL_H


#include "karaoke_engine.h"


/**
 * Runs the control thread's keyboard loop until 'q' or the end of input.
 * Every key is followed by Enter, since getchar() reads whole lines.
 * @param engine is the KaraokeEngine the keys control.
 */
void run_controls(KaraokeEngine *engine);


#endif // CONTROL_H
