/**
 * @file tuner.h
 * @brief The tuning dial: station spots, detuning, tuning in and out
 *
 * There is one real program, but the dial has several station spots. Moving
 * the knob detunes the sound (static, whistle, muffled program); entering a
 * station's range tunes in, which lands part-way into something random.
 * At power-on the knob is always on a station: the nearest spot moves there.
 */

#ifndef TUNER_H
#define TUNER_H

#include <stdbool.h>

/**
 * @brief Set what happens on tuning in to / out of a station
 *
 * Both are called from the knob task.
 */
void tuner_init(void (*on_tune_in)(void), void (*on_tune_out)(void));

/**
 * @brief New knob position, 0..1 (from the knob task)
 */
void tuner_set_position(float position);

/**
 * @brief Call regularly (from the knob task); tunes in and out
 */
void tuner_tick(int elapsed_ms);

/**
 * @brief Drown the station in static (true), or let the dial decide again
 */
void tuner_hold_static(bool hold);

/**
 * @brief On a station? Always true when the tuning knob is disabled.
 */
bool tuner_on_station(void);

/**
 * @brief Dial position 0..1, or -1 if the tuning knob is disabled
 */
float tuner_get_position(void);

#endif // TUNER_H
