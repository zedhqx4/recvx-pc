#ifndef _CAMERA_H_
#define _CAMERA_H_

#include "types.h"

void bhInitCamera();
void bhControlCamera();
void bhMakeCameraVector();
void bhGetCameraPosition();

/* PC debug free camera. */
int bhDebugCameraToggle(void);
int bhDebugCameraActive(void);
void bhDebugCameraMouseMotion(float xrel, float yrel);
void bhDebugCameraUpdate(void);
void bhDebugCameraRestoreGameCameraVectors(void);

#endif
