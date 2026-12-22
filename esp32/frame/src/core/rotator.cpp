#include "rotator.h"


static int64_t floorDiv(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }
static int64_t floorMod(int64_t a, int64_t b) { return a - floorDiv(a, b) * b; }

int64_t Rotator::nextChange(int64_t now) const {
  if (store_.settings.paused || store_.photos.size() < 2) return -1;
  int64_t changed = store_.changed < now ? store_.changed : now;   // a clock set back must not freeze the frame
  int64_t due = changed + (int64_t)store_.settings.interval * 60;
  return afterQuiet(due > now ? due : now);
}

int64_t Rotator::afterQuiet(int64_t when) const {
  const Settings &s = store_.settings;
  if (!s.quiet) return when;
  int64_t local = when + (int64_t)store_.tz * 60;
  int minute = (int)floorMod(floorDiv(local, 60), 1440);
  int start = s.quietFrom, end = s.quietTo;
  bool inside = start < end ? (start <= minute && minute < end) : (minute >= start || minute < end);
  if (!inside) return when;
  return (floorDiv(local, 60) + floorMod(end - minute, 1440)) * 60 - (int64_t)store_.tz * 60;
}

std::string Rotator::neighbour(const std::string &showing, int by) {
  auto &photos = store_.photos;
  if (store_.settings.order == "shuffle" && by > 0 && photos.size() > 1) {
    std::vector<std::string> queue;
    for (auto &i : store_.queue)
      if (i != showing && store_.has(i)) queue.push_back(i);
    if (queue.empty()) {
      for (auto &p : photos)
        if (p.id != showing) queue.push_back(p.id);
      for (size_t i = queue.size() - 1; i > 0; i--) {
        uint32_t r;
        env_.random((uint8_t *)&r, sizeof(r));
        std::swap(queue[i], queue[r % (i + 1)]);
      }
    }
    std::string first = queue[0];
    store_.queue.assign(queue.begin() + 1, queue.end());
    return first;
  }
  int at = store_.index(showing);
  if (at < 0) return photos[0].id;
  int n = (int)photos.size();
  return photos[((at + by) % n + n) % n].id;
}

Job Rotator::decide() {
  if (store_.changed > env_.now()) {
    // The clock started over (a power cut): the last change would lie in the future for years, and no
    // change would ever come due. Count from now.
    store_.changed = env_.now();
    store_.save();
  }
  Want want = want_;
  std::string wantId = wantId_;
  int wantBy = wantBy_;
  want_ = NOTHING;
  const std::string &showing = store_.showing;
  std::string target = store_.has(showing) ? showing : "";
  bool any = !store_.photos.empty();
  if (want == SHOW && store_.has(wantId)) {
    target = wantId;
  } else if (want == STEP && any) {
    target = neighbour(showing, wantBy);
  } else if (any) {
    int64_t due = nextChange();
    if (target.empty() || (due >= 0 && env_.now() >= due)) target = neighbour(showing, +1);
  }
  Job job;
  if (target.empty()) {
    // no photos: the panel says what to do next, which depends on whether a phone is paired
    job.kind = Job::NOTICE;
    job.paired = !store_.phones.empty();
    // "ready to pair" is always upright and carries the frame's own name (notice.h)
    job.portrait = !job.paired || store_.settings.hang == "portrait";
    job.key = std::string("\x01notice ") + (job.paired ? "photos " + store_.settings.hang : "pair " + store_.ownName());
    if (job.key == onPanel_) job.kind = Job::NONE;
  } else if (target != onPanel_) {
    job.kind = Job::PHOTO;
    job.id = target;
    job.key = target;
  }
  return job;
}

void Rotator::drawn(const Job &job, bool ok) {
  if (!ok) {
    onPanel_ = "\x01unknown";
    return;
  }
  onPanel_ = job.key;
  if (job.kind == Job::NOTICE) {
    store_.showing.clear();
  } else {
    store_.showing = job.id;
    store_.changed = env_.now();
  }
  store_.save();
}

void Rotator::skip(const std::string &failed) {
  int at = store_.index(failed);
  int n = (int)store_.photos.size();
  if (at < 0 || n < 2) return;
  show(store_.photos[(at + 1) % n].id);
}
