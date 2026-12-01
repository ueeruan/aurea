// Runs on the macOS CI host without submitting invalid work to a real GPU.
// Fake command-buffer states exercise the exact retirement helper used by Metal.
#import <Foundation/Foundation.h>
#include "MetalFrameCompletion.hpp"
#include <cstdio>

@interface TestCommandBufferState : NSObject
@property(nonatomic) MTLCommandBufferStatus status;
@property(nonatomic) NSUInteger commits;
@property(nonatomic) NSUInteger presentations;
- (void)commit;
- (void)presentDrawable:(id<MTLDrawable>)drawable;
@end
@implementation TestCommandBufferState
- (void)commit { ++_commits; }
- (void)presentDrawable:(id<MTLDrawable>)drawable { if (drawable) ++_presentations; }
@end

using namespace aurea;
using namespace aurea::mtl;

struct TestFrame {
    id<MTLCommandBuffer> cmd = nil;
    u64 frameNumber = 0;
    bool submitted = true;
    u32 releases = 0;
};

static id<MTLCommandBuffer> buffer(MTLCommandBufferStatus status) {
    TestCommandBufferState* state = [TestCommandBufferState new];
    state.status = status;
    return (id<MTLCommandBuffer>)state;
}

static int checks = 0;
#define REQUIRE(condition) do { ++checks; if (!(condition)) { \
    std::fprintf(stderr, "Metal completion check failed at line %d: %s\n", __LINE__, #condition); return 1; \
} } while (0)

int main() {
    @autoreleasepool {
        id<MTLDrawable> drawable = (id<MTLDrawable>)[NSObject new];
        id<MTLDrawable> held = nil;
        TestCommandBufferState* complete = [TestCommandBufferState new];
        commit_presentable_frame((id<MTLCommandBuffer>)complete, drawable, true, held);
        REQUIRE(complete.commits == 1 && complete.presentations == 1 && held == nil);
        TestCommandBufferState* discarded = [TestCommandBufferState new];
        commit_presentable_frame((id<MTLCommandBuffer>)discarded, drawable, false, held);
        REQUIRE(discarded.commits == 1 && discarded.presentations == 0);
        REQUIRE(held == drawable); // no layer reuse before its GPU completion
        held = nil; // the actual backend clears only after its frame fence
        TestCommandBufferState* offscreen = [TestCommandBufferState new];
        commit_presentable_frame((id<MTLCommandBuffer>)offscreen, nil, false, held);
        REQUIRE(offscreen.commits == 1 && offscreen.presentations == 0 && held == nil);
        REQUIRE(!command_buffer_terminal((id<MTLCommandBuffer>)discarded));
        discarded.status = MTLCommandBufferStatusCompleted;
        REQUIRE(command_buffer_terminal((id<MTLCommandBuffer>)discarded));
        TestFrame frames[5];
        for (u32 i = 0; i < 5; ++i) {
            frames[i].cmd = buffer(MTLCommandBufferStatusScheduled);
            frames[i].frameNumber = i + 1;
        }
        auto release = [](TestFrame& frame) { ++frame.releases; };
        auto wait = [&](Status result) {
            return finish_frame_wait(frames[2], frames, 5, &frames[3], result, release);
        };
        REQUIRE(wait(Status{Errc::Timeout}).code() == Errc::Timeout);
        for (const auto& frame : frames) REQUIRE(frame.submitted && frame.releases == 0);
        // InvalidState is not evidence of GPU completion either.
        REQUIRE(wait(Status{Errc::InvalidState}).code() == Errc::InvalidState);
        REQUIRE(frames[2].submitted && frames[2].releases == 0);

        ((TestCommandBufferState*)frames[0].cmd).status = MTLCommandBufferStatusCompleted;
        ((TestCommandBufferState*)frames[2].cmd).status = MTLCommandBufferStatusError;
        ((TestCommandBufferState*)frames[3].cmd).status = MTLCommandBufferStatusCompleted;
        ((TestCommandBufferState*)frames[4].cmd).status = MTLCommandBufferStatusCompleted;
        REQUIRE(wait(Status{Errc::OutOfDeviceMemory}).code() == Errc::OutOfDeviceMemory);
        REQUIRE(!frames[0].submitted && frames[0].releases == 1);
        REQUIRE(frames[1].submitted && frames[1].releases == 0); // older, but still pending
        REQUIRE(!frames[2].submitted && frames[2].releases == 1);
        REQUIRE(frames[3].submitted && frames[3].releases == 0); // current frame
        REQUIRE(frames[4].submitted && frames[4].releases == 0); // newer submission
        REQUIRE(wait(Status{Errc::OutOfDeviceMemory}).ok()); // report failure once
        REQUIRE(frames[2].releases == 1); // never release twice

        frames[2].submitted = true; frames[2].releases = 0;
        REQUIRE(wait(Status{Errc::InvalidState}).code() == Errc::InvalidState);
        REQUIRE(!frames[2].submitted && frames[2].releases == 1); // Error without NSError
        frames[2].submitted = true; frames[2].releases = 0;
        ((TestCommandBufferState*)frames[2].cmd).status = MTLCommandBufferStatusCompleted;
        REQUIRE(wait(OkStatus).ok());
        REQUIRE(!frames[2].submitted && frames[2].releases == 1);
        // begin_frame recycles with no open current frame. A terminal error
        // releases this slot, so the next begin can submit fresh work.
        frames[1].submitted = true; frames[1].releases = 0;
        ((TestCommandBufferState*)frames[1].cmd).status = MTLCommandBufferStatusError;
        REQUIRE(finish_frame_wait(frames[1], frames, 5, static_cast<TestFrame*>(nullptr),
            Status{Errc::OutOfDeviceMemory}, release).code() == Errc::OutOfDeviceMemory);
        REQUIRE(!frames[1].submitted && frames[1].releases == 1);
        REQUIRE(finish_frame_wait(frames[1], frames, 5, static_cast<TestFrame*>(nullptr),
            Status{Errc::OutOfDeviceMemory}, release).ok());
        frames[2].submitted = true; frames[2].releases = 0; frames[2].cmd = nil;
        REQUIRE(wait(Status{Errc::InvalidState}).code() == Errc::InvalidState);
        REQUIRE(frames[2].submitted && frames[2].releases == 0); // no actual completion proof

        // Export-only auxiliary cleanup: success of retirement must preserve
        // failure of the actual command, and unknown completion stays owned.
        Status auxiliaryFailure;
        id<MTLCommandBuffer> auxiliary = buffer(MTLCommandBufferStatusScheduled);
        REQUIRE(export_command_completion(auxiliary, Status{Errc::InvalidState}, auxiliaryFailure).code() == Errc::InvalidState);
        REQUIRE(auxiliaryFailure.ok());
        REQUIRE(export_command_completion(auxiliary, OkStatus, auxiliaryFailure).code() == Errc::Timeout);
        ((TestCommandBufferState*)auxiliary).status = MTLCommandBufferStatusError;
        REQUIRE(export_command_completion(auxiliary, Status{Errc::OutOfDeviceMemory, "auxiliary OOM"}, auxiliaryFailure).ok());
        REQUIRE(auxiliaryFailure.code() == Errc::OutOfDeviceMemory && auxiliaryFailure.detail() == "auxiliary OOM");
        REQUIRE(export_command_completion(auxiliary, Status{Errc::InvalidState}, auxiliaryFailure).ok());
        REQUIRE(auxiliaryFailure.code() == Errc::OutOfDeviceMemory); // first original failure survives
        REQUIRE(export_command_completion(auxiliary, Status{Errc::DeviceLost}, auxiliaryFailure).code() == Errc::DeviceLost);
        REQUIRE(export_command_completion(nil, Status{Errc::InvalidState}, auxiliaryFailure).code() == Errc::InvalidState);

        TestFrame unordered[2];
        unordered[0].frameNumber = 40;
        unordered[0].cmd = buffer(MTLCommandBufferStatusCompleted);
        unordered[1].frameNumber = 29;
        unordered[1].cmd = buffer(MTLCommandBufferStatusError);
        const auto observe = [](const TestFrame& frame) {
            if (frame.cmd.status == MTLCommandBufferStatusError)
                return Status{Errc::OutOfDeviceMemory, "older terminal frame"};
            return command_buffer_terminal(frame.cmd) ? OkStatus : Status{Errc::Timeout};
        };
        Status originalFrameError;
        REQUIRE(observe_export_frames(unordered, 2, static_cast<TestFrame*>(nullptr), originalFrameError, observe).ok());
        REQUIRE(originalFrameError.code() == Errc::OutOfDeviceMemory && originalFrameError.detail() == "older terminal frame");
        REQUIRE(unordered[0].submitted && unordered[1].submitted && unordered[0].releases == 0 && unordered[1].releases == 0);
        ((TestCommandBufferState*)unordered[1].cmd).status = MTLCommandBufferStatusScheduled;
        originalFrameError = OkStatus;
        REQUIRE(observe_export_frames(unordered, 2, static_cast<TestFrame*>(nullptr), originalFrameError, observe).code() == Errc::Timeout);
        REQUIRE(unordered[0].submitted && unordered[1].submitted && originalFrameError.ok());
        REQUIRE(observe_export_frames(unordered, 2, &unordered[0], originalFrameError, observe).code() == Errc::Timeout);

        // Resource ownership and the result of a submitted command are
        // independent. Failed work can release textures immediately, but a
        // newer successful wait must not turn an older export failure into OK.
        TestFrame inFlight[2];
        inFlight[0].frameNumber = 41;
        inFlight[0].cmd = buffer(MTLCommandBufferStatusError);
        inFlight[1].frameNumber = 42;
        inFlight[1].cmd = buffer(MTLCommandBufferStatusScheduled);
        const TestFrame* noCurrent = nullptr;
        REQUIRE(!frame_owns_pending_resources(inFlight[0], noCurrent));
        REQUIRE(frame_owns_pending_resources(inFlight[1], noCurrent));
        REQUIRE(frame_owns_pending_resources(inFlight[0], static_cast<const TestFrame*>(&inFlight[0])));
        ((TestCommandBufferState*)inFlight[1].cmd).status = MTLCommandBufferStatusCompleted;
        REQUIRE(finish_frame_wait(inFlight[1], inFlight, 2, static_cast<TestFrame*>(nullptr),
            OkStatus, release).ok());
        REQUIRE(!inFlight[1].submitted && inFlight[1].releases == 1);
        REQUIRE(inFlight[0].submitted && inFlight[0].releases == 0);
        REQUIRE(finish_frame_wait(inFlight[0], inFlight, 2, static_cast<TestFrame*>(nullptr),
            Status{Errc::OutOfDeviceMemory}, release).code() == Errc::OutOfDeviceMemory);
        REQUIRE(!inFlight[0].submitted && inFlight[0].releases == 1);
    }
    std::printf("Metal frame completion: %d checks passed; no GPU fault injected\n", checks);
    return 0;
}
