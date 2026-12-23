#ifndef LV_VIEW_MOTION_H
#define LV_VIEW_MOTION_H
#include <math.h>
#include <stdint.h>
#include <string.h>
/* Manual, transient camera rotation, in radians. No sensor integration. */
typedef struct {
    float yaw, pitch, roll;
} ViewAngles;
#define VIEW_LOOK_YAW .22f
#define VIEW_LOOK_PITCH .16f
#define VIEW_TRANSFORM_ROLL .035f
static inline float view_limit(float x, float m) {
    return fminf(m, fmaxf(-m, x));
}
static inline ViewAngles view_angles_safe(ViewAngles a) {
    if (!isfinite(a.yaw) || !isfinite(a.pitch) || !isfinite(a.roll))
        return (ViewAngles){0};
    return (ViewAngles){view_limit(a.yaw, VIEW_LOOK_YAW), view_limit(a.pitch, VIEW_LOOK_PITCH),
                        view_limit(a.roll, VIEW_TRANSFORM_ROLL)};
}
static inline float view_smooth(float old, float target, float progress) {
    float next = old + (target - old) * progress;
    return target == 0 && fabsf(next) < .00005f ? 0 : next;
}
/* Published once from Vita's game loop before input. The archive copies
   the same snapshot for touch picking and subsequent scene rendering. */
void hub_set_view_motion(ViewAngles);
ViewAngles hub_get_view_motion(void);
void hub_set_view_manual_hold(int held);
int hub_view_manual_held(void);
#endif
