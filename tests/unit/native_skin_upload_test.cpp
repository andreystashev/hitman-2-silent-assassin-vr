#include "game/player/native_skin_upload.hpp"
#include <cstdio>
#include <cstdlib>
namespace {
unsigned checks = 0;
void Check(bool v, const char* t) {
    ++checks;
    if (!v) {
        std::fprintf(stderr, "FAIL: %s\n", t);
        std::exit(1);
    }
}
} // namespace
int main() {
    using namespace NativeSkinUpload;
    Batch batch;
    Key key{1, 2, 3, 4, 5, 6, 4, 0, 7};
    unsigned builds = 0;
    Matrix source[4]{};
    const auto build = [&](Matrix* output) {
        ++builds;
        for (unsigned i = 0; i < key.count; ++i)
            for (unsigned n = 0; n < 12; ++n)
                output[i].values[n] = float(i * 12 + n);
        return true;
    };
    float a[12]{}, b[12]{};
    Check(batch.Prepare(key, source, build) && batch.Copy(0, sizeof a, a),
          "first upload validates and captures the full native source");
    Check(batch.Prepare(key, source,
                        [&](Matrix*) {
                            ++builds;
                            return false;
                        }) &&
              batch.Copy(48, sizeof b, b) && builds == 1 && a[11] == 11 && b[0] == 12,
          "later chunks cannot mix a new rejection with previously corrected bones");
    auto changed = key;
    ++changed.record;
    Check(!batch.Prepare(changed, source,
                         [&](Matrix*) {
                             ++builds;
                             return false;
                         }) &&
              !batch.Copy(0, sizeof a, a),
          "rejected source never reuses preceding corrected data");
    Check(!batch.Prepare(changed, source, build) && builds == 2,
          "all unchanged chunks of a rejected source consistently pass through");
    changed.eye = 1;
    Check(batch.Prepare(changed, source, build) && builds == 3,
          "the other eye receives its own validated source");
    source[1].values[0] = .5f;
    Check(batch.Prepare(changed, source, build) && builds == 4,
          "changed source bytes rebuild even when preparation record, frame and address are reused");
    auto nextRecord = changed;
    ++nextRecord.record;
    Check(batch.Reusable(nextRecord, source),
          "same owned source, pair and eye can be a GPU-verified candidate despite a new observation serial");
    auto mismatch = nextRecord;
    ++mismatch.pair;
    Check(!batch.Reusable(mismatch, source), "a different stereo pair cannot reuse the palette");
    mismatch = nextRecord;
    mismatch.eye = 0;
    Check(!batch.Reusable(mismatch, source), "a different eye cannot reuse the palette");
    mismatch = nextRecord;
    ++mismatch.player;
    Check(!batch.Reusable(mismatch, source), "another actor cannot reuse the palette");
    mismatch = nextRecord;
    ++mismatch.cache;
    Check(!batch.Reusable(mismatch, source), "another bone cache cannot reuse the palette");
    mismatch = nextRecord;
    ++mismatch.data;
    Check(!batch.Reusable(mismatch, source), "another allocation cannot reuse the palette");
    mismatch = nextRecord;
    ++mismatch.bones;
    Check(!batch.Reusable(mismatch, source), "another bone array cannot reuse the palette");
    mismatch = nextRecord;
    --mismatch.count;
    Check(!batch.Reusable(mismatch, source), "different palette length cannot reuse the palette");
    mismatch = nextRecord;
    ++mismatch.primitive;
    Check(!batch.Reusable(mismatch, source), "another outfit primitive cannot reuse the palette");
    mismatch = nextRecord;
    mismatch.record = 0;
    Check(!batch.Reusable(mismatch, source), "an invalid observation serial cannot reuse the palette");
    source[1].values[1] = .25f;
    Check(!batch.Reusable(nextRecord, source),
          "changed native source cannot reuse an earlier corrected palette");
    source[1].values[1] = 0;
    Check(!batch.Copy(1, 16, a) && !batch.Copy(0, 15, a) && !batch.Copy(4 * 48, 16, a) &&
              !batch.Copy(4 * 48 - 16, 32, a),
          "partial ranges obey native alignment and palette bounds");
    changed.count = MaximumBones + 1;
    Check(!batch.Prepare(changed, source, build) && !batch.Copy(0, 16, a),
          "invalid metadata revokes a preceding source");
    changed = key;
    changed.player = 0;
    Check(!batch.Prepare(changed, source, build),
          "missing player ownership cannot produce a corrected upload");
    std::printf("Native skin upload batches: %u checks passed.\n", checks);
}
