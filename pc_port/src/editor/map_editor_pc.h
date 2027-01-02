#ifndef MAP_EDITOR_PC_H
#define MAP_EDITOR_PC_H

#ifdef __cplusplus
extern "C" {
#endif

/* Named spawn AI state presets (Inspector). Returns the filled count and writes
 * value/label pairs into the caller's arrays; label pointers stay valid for the
 * process lifetime. */
int MapEditorPC_SpawnStatePresets(const char* charaName, int* values, const char** labels, int maxCount);
const char* MapEditorPC_SpawnStateNote(const char* charaName);

#ifdef __cplusplus
}
#endif

#endif /* MAP_EDITOR_PC_H */
