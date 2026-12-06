#include "PipNfc.h"
#include "PipMfrc522Reader.h" // Default-disabled hardware path compiles on host.
#include <cassert>
#include <cstdio>
using namespace pip::nfc;
int main() {
  char box[37] = "550e8400-e29b-41d4-a716-446655440000";
  char session[37] = "enroll-one-time-session";
  Router router(box);
  Config config; memcpy(config.sourceBoxId, box, sizeof(box));
  config.revision=1; config.count=1;
  config.mappings[0].uid={{0, 0xab, 0xcd, 0xef},4};
  config.mappings[0].destination.kind=Kind::Telegram;
  strcpy(config.mappings[0].destination.routeId,"route_grandparents");
  const Uid known=config.mappings[0].uid, unknown={{1,2,3,4},4};
  char hex[21]; assert(known.hex(hex) && !strcmp(hex,"00abcdef"));
  assert(!Uid{}.hex(hex));
  MessageRoute snapshot;
  assert(!router.beginMessage(0,true,snapshot));
  assert(router.installTrustedConfig(config,0));
  assert(router.scan(known,1,true)==Scan::Selected);
  assert(router.beginMessage(2,true,snapshot));
  assert(!strcmp(snapshot.destination.routeId,"route_grandparents"));
  assert(router.scan(unknown,3,true)==Scan::Busy);
  assert(!router.installTrustedConfig(config,3));
  router.endMessage(true);
  assert(!router.beginMessage(4,true,snapshot));
  assert(router.scan(known,10,true)==Scan::Selected);
  assert(router.scan(unknown,11,true)==Scan::Unknown);
  assert(!router.beginMessage(12,true,snapshot));
  assert(router.scan(known,20,true)==Scan::Selected);
  assert(router.scan(known,21,false)==Scan::Offline);
  assert(!router.beginMessage(22,true,snapshot));
  assert(router.scan(known,30,true)==Scan::Selected);
  assert(!router.beginMessage(60030,true,snapshot));
  assert(router.openAuthorizedEnrollment(session,60040,120000,true));
  assert(!router.beginMessage(60041,true,snapshot));
  assert(router.scan(unknown,60042,true)==Scan::EnrollmentCaptured);
  EnrollmentCapture capture;
  assert(router.takeEnrollmentCapture(capture));
  assert(capture.uid==unknown && !strcmp(capture.sourceBoxId,box));
  assert(!router.takeEnrollmentCapture(capture));
  assert(router.scan(unknown,60043,true)==Scan::Unknown);
  assert(router.openAuthorizedEnrollment(session,60044,100,true));
  assert(router.scan(known,60144,true)==Scan::NeedsConfig);
  assert(router.scan(known,300000,true)==Scan::NeedsConfig);
  Config bad=config; bad.count=2; bad.mappings[1]=bad.mappings[0];
  assert(!router.installTrustedConfig(bad,300001));
  bad=config; strcpy(bad.mappings[0].destination.routeId,"silently_changed");
  assert(!router.installTrustedConfig(bad,300001));
  bad.revision=2; assert(router.installTrustedConfig(bad,300001));
  assert(!router.installTrustedConfig(config,300002));
  assert(router.scan(known,300003,true)==Scan::Selected);
  assert(router.beginMessage(300004,true,snapshot)); router.endMessage(false);
  assert(router.beginMessage(300005,true,snapshot)); router.endMessage(true);
  Router wrap(box); assert(wrap.installTrustedConfig(config,UINT32_MAX-100));
  assert(wrap.scan(known,UINT32_MAX-90,true)==Scan::Selected);
  assert(wrap.beginMessage(10,true,snapshot)); wrap.endMessage(false);
  assert(!wrap.beginMessage(60000,true,snapshot));
  std::puts("PASS: UID format; immutable route; busy lock; unknown/offline fail-closed; expiry; enrollment; duplicate/revision rejection; millis rollover");
}
