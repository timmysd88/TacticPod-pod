#include "../tcb3/harness.cpp"
#include "../../src/reset_markers.cpp"

ResetMarkers::Store markerStore;
uint32_t markerInfo[4]{};
extern "C" unsigned markerBoot(unsigned){
  init(0);markerStore=ResetMarkers::Store{};markerStore.begin(model,nowMs);return 0;
}
extern "C" unsigned markerTick(unsigned ticks){
  while(ticks-- && markerStore.result()==ResetMarkers::Result::Working)markerStore.update(++nowMs);
  markerInfo[0]=unsigned(markerStore.result());markerInfo[1]=markerStore.epoch();
  markerInfo[2]=sizeof(markerStore);markerInfo[3]=markerStore.error()!=nullptr;
  return markerInfo[0];
}
extern "C" unsigned markerAdvance(unsigned){return markerStore.advance(nowMs);}
