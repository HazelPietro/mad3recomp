#pragma once

struct PPCContext;

// Host-side mission replay launch helper.
// Arms a mission row id (GAM Missions table index) so the next in-game
// Story > Replay selection launches that mission with MAP_ReplayActive set.
void ArmMissionReplay(int mission_id);
void CancelMissionReplay();
bool IsMissionReplayArmed(int* mission_id);

// Real in-game Story > Replay paging (6 visible rows per page for all missions
// of the selected city). Guest-thread hooks update the live dialog cells.
bool IsReplayMenuActive();
void RequestReplayMenuPage(int delta);
void RequestReplayMenuClose();
void ReplayMenuInputTick(PPCContext& ctx, u8* base);
void ReplayMenuPageInfo(int* page, int* page_count, int* city, int* mission_count);
