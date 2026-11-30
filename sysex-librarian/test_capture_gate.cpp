#include "capture_gate.hpp"

#include <initializer_list>

int main() {
    using librarian::CaptureGate;
    using Status = CaptureGate::Status;
    for (const auto completion : {Status::kWaiting, Status::kReady}) {
        CaptureGate gate;
        if (!gate.begin() || gate.begin())
            return 1;
        gate.finish(completion);
        if (gate.status() != Status::kLost || gate.begin() || gate.seal() != Status::kLost)
            return 2;
    }

    CaptureGate ordered;
    if (!ordered.begin())
        return 3;
    ordered.finish(Status::kWaiting);
    if (!ordered.begin())
        return 4;
    ordered.finish(Status::kReady);
    if (ordered.begin() || ordered.seal() != Status::kReady || ordered.begin())
        return 5;
}
