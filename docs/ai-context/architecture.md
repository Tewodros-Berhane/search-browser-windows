# Search for Windows architecture

Evidence: ../../../docs/01-architecture-and-stack.md, ../../CMakeLists.txt,
../../src/core, ../../src/engine, ../../src/ui, ../../src/app.

C++20, Win32, DirectComposition, Direct2D/DirectWrite and WebView2 composition hosting.
Core model/persistence logic, native UI helpers, engine lifecycle and app shell have
separate targets. Preserve existing design tokens, spring motion and JSON schemas.
Keep RAII, compile warning gates and isolated SEARCH_PROBE test worlds.
No AI product features, .NET runtime or bundled CEF/Electron architecture changes.

Open questions: folder SyncMerge claims conflict with ../../../search/SYNC.md's
CloudKit contract; G15 extension proposals differ from earlier engine limitations.
Preserve both records; obtain a product/architecture decision before implementing.
