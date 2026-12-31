// Compile after each test translation unit with -DNDEBUG. Verify that
// assert still evaluates setup expressions without running the whole suite.
static_assert([] {
    bool evaluated = false;
    assert((evaluated = true));
    return evaluated;
}(), "GBA test assertions must evaluate their arguments under NDEBUG");
