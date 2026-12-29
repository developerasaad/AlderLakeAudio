// Copyright (c) 2026 Asaad Khan.
// All rights reserved.

/// The state of the combo jack. `.unknown` is the result of a failed read and
/// the state published after a fatal error.
public enum JackState: String, Equatable, CaseIterable {
    case unplugged = "Unplugged"
    case headphones = "Headphones"
    case headset = "Headset"
    case unknown = "Unknown"
}
