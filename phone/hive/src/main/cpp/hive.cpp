// The rules of the Hive for the phone: the same code as on every PC. The app talks to the PCs, and everything they say about the Hive goes through
// here before it counts. The key of the phone never comes here, Android keeps it.
#include "household.h"
#include "version.h"
#include "web_card.h"
#include "album.h"
#include <jni.h>

using namespace chubby;

static std::string text(JNIEnv *java, jstring value) {
  const auto bytes = java->GetStringUTFChars(value, nullptr);
  std::string result(bytes);
  java->ReleaseStringUTFChars(value, bytes);
  return result;
}

// Whatever can hold any characters travels as bytes. As text Java would write some of them in another way, and a signed record has only one.
static std::string bytes(JNIEnv *java, jbyteArray value) {
  std::string result(size_t(java->GetArrayLength(value)), '\0');
  java->GetByteArrayRegion(value, 0, jsize(result.size()), reinterpret_cast<jbyte *>(result.data()));
  return result;
}

static Json record(JNIEnv *java, jbyteArray value) { return parse_record(bytes(java, value)); }

// Whatever is wrong with what a PC sent, the app only has to know that it doesn't count.
template<class Work>
static jbyteArray checked(JNIEnv *java, Work work) try {
  const auto bytes = work().dump();
  const auto result = java->NewByteArray(jsize(bytes.size()));
  if (result) java->SetByteArrayRegion(result, 0, jsize(bytes.size()), reinterpret_cast<const jbyte *>(bytes.data()));
  return result;
} catch (const std::exception &) {
  java->ThrowNew(java->FindClass("java/lang/SecurityException"), "This isn't valid for the Hive");
  return nullptr;
}

extern "C" JNIEXPORT jfloatArray JNICALL Java_chubby_phone_PhotoLayout_tiles(JNIEnv *java, jobject, jfloatArray sizes) {
  const jsize count = java->GetArrayLength(sizes);
  if (count < 2 || count > 5) return nullptr;
  float ratios[5];
  java->GetFloatArrayRegion(sizes, 0, count, ratios);
  const auto tiles = album(std::span<const float>(ratios, size_t(count)));
  auto result = java->NewFloatArray(4 * count);
  if (result) for (jsize i = 0; i < count; ++i) java->SetFloatArrayRegion(result, 4 * i, 4, tiles[i].data());
  return result;
}

extern "C" JNIEXPORT jboolean JNICALL Java_chubby_phone_Web_eligible(JNIEnv *java, jobject, jstring url) {
  return web::eligible(text(java, url));
}

extern "C" JNIEXPORT jboolean JNICALL Java_chubby_phone_Web_allowed(JNIEnv *java, jobject, jbyteArray ip) {
  const auto address = bytes(java, ip);
  return address.size() == 4 && web::public_address(reinterpret_cast<const unsigned char *>(address.data()));
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_chubby_phone_Web_card(JNIEnv *java, jobject, jstring url, jbyteArray html) {
  return checked(java, [&] { return web::card(text(java, url), bytes(java, html)); });
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_chubby_hive_Hive_write(JNIEnv *java, jobject, jbyteArray message) {
  return checked(java, [&] { return Json::parse(bytes(java, message)); });
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_chubby_hive_Hive_knock(JNIEnv *java, jobject, jbyteArray invitation, jstring pc) {
  return checked(java, [&]() -> Json {
    const auto file = record(java, invitation);
    require(Invitation::read(file, release).sponsors.contains(text(java, pc)));
    return {{"op","join"}, {"invitation",file}};
  });
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_chubby_hive_Hive_join(JNIEnv *java, jobject, jbyteArray invitation, jstring pc, jstring self, jbyteArray answer) {
  return checked(java, [&] {
    const auto told = record(java, answer);
    require(told.at("ok") == true);
    return Household::join(Invitation::read(record(java, invitation), release), text(java, pc), text(java, self), told.at("copy")).snapshot();
  });
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_chubby_hive_Hive_question(JNIEnv *java, jobject, jbyteArray hive, jstring pc, jbyteArray name) {
  return checked(java, [&]() -> Json {
    const auto own = Household::restore(record(java, hive));
    require(own.state().members.contains(text(java, pc)));
    return {{"op","sync"}, {"heads",own.heads()}, {"copy",own.snapshot()}, {"phone",bytes(java, name)}};
  });
}

extern "C" JNIEXPORT jbyteArray JNICALL Java_chubby_hive_Hive_meet(JNIEnv *java, jobject, jbyteArray hive, jstring pc, jstring self, jbyteArray answer) {
  return checked(java, [&] {
    const auto told = record(java, answer);
    require(told.at("ok") == true);
    const auto next = Household::restore(record(java, hive)).merge(text(java, pc), told.at("copy"), told.at("heads").get<std::set<std::string>>());
    // A PC that knows this phone has been removed only says no. So this would be wrong.
    require(next.state().members.contains(text(java, self)));
    return next.snapshot();
  });
}

extern "C" JNIEXPORT jobjectArray JNICALL Java_chubby_hive_Hive_members(JNIEnv *java, jobject, jbyteArray hive) try {
  const auto own = Household::restore(record(java, hive));
  if (own.state().conflict()) return nullptr;
  const auto &members = own.state().members;
  const auto list = java->NewObjectArray(jsize(members.size()), java->FindClass("java/lang/String"), nullptr);
  jsize next = 0;
  for (const auto &[id, key] : members) java->SetObjectArrayElement(list, next++, java->NewStringUTF(id.c_str()));
  return list;
} catch (const std::exception &) {
  java->ThrowNew(java->FindClass("java/lang/SecurityException"), "This isn't valid for the Hive");
  return nullptr;
}
