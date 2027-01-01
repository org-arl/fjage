# Release Notes

### Not released

* Bugfix: An agent stopped before its thread starts now terminates, so shutting down a container right after adding an agent to it no longer hangs
* Add `Gateway.agents()`, `Gateway.services()` and `Gateway.canLocateAgent()` to list the agents and services visible through a Java gateway, and to check if an agent is visible
* Bugfix: Starting a platform that holds a master container and its slave containers no longer takes 15 seconds
* Bugfix: `SlaveContainer.canLocateAgent()` now finds agents in other slave containers and gateway agents, so a slave container no longer accepts an agent name that is in use elsewhere
* Fix `WebServer` uploads to save files under their submitted names instead of URL-encoded names; names that are not plain file names (absolute paths, path components, `.` or `..`) are rejected with HTTP 400
* Bugfix: Typed values such as arrays and dates now decode at any depth inside `GenericMessage` and parameter values, in either key order; other objects decode to maps that keep their key order and any `clazz` key
* Bugfix: JSON messages now decode when `data` comes before `clazz` (#38)
* Bugfix: `GenericMessage` subclasses now decode, `GenericMessage` payload values can be `null` when sending and receiving, and a received `sentAt` is read into the message header instead of the payload
* Bugfix: `GenericMessage` now sends its `sentAt` header to remote containers and gateways, and `msg.sentAt` in Groovy reads that header instead of the payload
* Change `GenericMessage` to reject keys named after message headers (`msgID`, `inReplyTo`, `perf`, `recipient`, `sender`, `sentAt`) when sending to a remote container; the message is not relayed, a warning is logged, and `send` returns `false` unless the message was delivered locally
* Change JSON decoding to reject a Base64 primitive array whose length is not a whole number of elements, or whose `clazz` names a different primitive array type than the field; such a message is now dropped with a warning, where before it was delivered with a truncated or reinterpreted array
* Bugfix: `null` elements in plain JSON arrays of `float[]` and `double[]` now decode as NaN, as fjage.js sends them, instead of failing the message
* Deprecate `Message.getJsonCache()` and `setJsonCache()`, which fjåge doesn't use; a cached string goes stale when the message changes
* Bugfix: A `ParameterRsp` received without `readonly`, as fjagepy sends it, no longer throws a `NullPointerException` from `isReadonly()` and `set()`, and a missing `index` now decodes as -1 instead of 0
* Bugfix: `Tunnel` now logs and skips a line it can't decode, instead of closing the connection
* Bugfix: `JsonMessage.addTypeHierarchyAdapter()` and `addTypeAdapterFactory()` are now safe to call while other threads encode or decode messages
* Bugfix: JSON encoding now writes `<`, `>`, `&`, `=` and `'` in strings as themselves instead of `\u003c`, `\u003e`, `\u0026`, `\u003d` and `\u0027`; Java, JavaScript, Python and Julia peers decode both forms the same, but C gateway apps now receive these characters unescaped, where before they saw the `\u` escapes
* Bugfix: `TcpHubConnector` no longer discards incoming zero bytes when Telnet mode is disabled
* Bugfix: JSON messages now keep null fields that follow a nested message, and requests and responses without a message no longer send `"message":null`
* Bugfix: `TcpHubConnector` in Telnet mode now decodes an escaped `0xFF` byte (`IAC IAC`) as data instead of discarding it and the byte that follows
* Change `Platform.nanoTime()` to be a monotonic clock for measuring elapsed time, and fix `DiscreteEventSimulator.nanoTime()` to return nanoseconds (it returned microseconds)
* Bugfix: Measure delays, timeouts and timed behaviors as elapsed time, so system clock changes no longer make them fire early or late; this covers `Agent.delay()`, `receive()`, `request()`, fluent request timeouts, `WakerBehavior`, `TickerBehavior`, `BackoffBehavior`, `PoissonBehavior`, `Gateway.receive()`, `ConnectionHandler` dead-peer detection and `Observer` rate limiting
* Bugfix: `Future.get(timeout, unit)` on a fluent request now returns at its timeout when no response arrives, instead of waiting for the next message, and honours sub-millisecond timeouts
* Bugfix: A timed `block()`, and so `delay()`, `receive()` and timed behaviors, no longer waits until the next message when its timer fires before the agent starts waiting

### 2.7.0

* Add `prepareMultiResponseRequest()` fluent API for requests with several responses, such as an `AGREE` followed by `INFORM` messages
* Add an `Observer` agent with a web interface for viewing, filtering and rate-limiting message traffic in a container
* Add `DeleteFileReq` for deleting files and directories through a shell agent, and normalize paths used for cached file reads
* Change `AgentID.send(Message)` to return the message delivery result; code compiled against an earlier fjåge release must be recompiled if it uses this method
* Add global and per-context error handlers to `WebServer`, and allow a separate temporary directory for file uploads
* Change `WebServer.getInstance()` to start the web server immediately and throw `UncheckedIOException` if it cannot start (e.g. port already in use); `WebServer.start()` is deprecated and does nothing
* Change `WebServer.addHandler()` to reject a context that is already in use; `WebSocketHubConnector` and `WebSocketServer` throw `UncheckedIOException` if the web server cannot start or the context is taken, and `MasterContainer.openWebSocketServer()` returns `false`
* Change `TcpHubConnector` to bind its port in the constructor and throw `UncheckedIOException` on failure, and detect port overlaps on macOS
* Change `SerialPortConnector` to throw `IOException`, including the OS error code, when the serial port cannot be opened
* Log `TcpServer` bind failures instead of ignoring them
* Allow WebSocket upgrades on bare context paths and handle empty web servers safely
* Use UTF-8 for TCP and WebSocket transport and for console and connector shells, regardless of the JVM default charset
* Prevent `MessageListener` exceptions and lock-ordering hazards from disrupting container message delivery
* Bugfix: Fluent requests no longer leave a behavior behind that discards later responses to the request
* Bugfix: Allow sandboxed scripts running under a `SecurityManager` to send messages to remote containers
* Bugfix: Log exceptions thrown by scheduled tasks in `RealTimePlatform`, and keep running later tasks
* Bugfix: Copy caller buffers in `BlockingByteQueue` writes, and fix slice validation and end-of-stream handling in `BlockingByteQueue` and pseudo streams
* Bugfix: Honor negative `GetFileReq` offsets (relative to end of file), and fix cached read positions
* Bugfix: Hash objects in `Store` without buffering their full serialized form
* Bugfix: Honor `Gateway.receive()` timeouts when called from non-agent threads, including during exceptions and shutdown
* Bugfix: Avoid null pointer exceptions and check-then-reread races when a `SlaveContainer` loses its master connection
* Bugfix: Treat unknown parameter enum constants as named parameters so the rest of a JSON message can still be deserialized
* Bugfix: Render nested shell documentation sections without collapsing their content into bullet lists
* Update the bundled web shell to xterm.js 6.0.0 and update related add-ons
* Update Commons Lang to 3.21.0, Commons IO to 2.22.0 and Gson to 2.14.0

### 2.6.0

* Add `services()` to the Gateway API to list all services visible through a gateway
* Split gateway default timeouts: 1 s for `request()`, 6 s for directory queries and 0 for `receive()`
* Gateway spec: allow constructors to throw on first-connect failure, instead of only returning `null`
* Add connection IDs and `TunnelConnectionNtf` connection notifications to the Tunnel agent
* Improve `MasterContainer` scalability by handling directory queries asynchronously and in parallel
* Improve detection and cleanup of unresponsive/dead peers in `ConnectionHandler`, and fix shutdown races
* Bugfix: WebSocket writes are now bounded and non-blocking, so a slow client can no longer stall the container
* Bugfix: Correct handling of closed state in `BlockingByteQueue`, `PseudoInputStream` and `PseudoOutputStream`
* Chore: Migrate the developer's guide from Sphinx/ReadTheDocs to Quarto
* Browser gateways are no longer cached: each `new Gateway()` creates a new connection with its own options, matching Node.js behavior
* Classify gateway connections (single `gateway-` prefixed agent) as lightweight: not asked directory queries.

### 2.5.0

* Add support for 2D integer arrays in the C gateway
* Improve support for statically compiled Groovy code, including `AgentID <<`, `topic()`, and FSM definitions
* Add shell output logging and a hidden `logLevel` parameter
* Bugfix: Clamp negative schedule delays to zero in `RealTimePlatform`

### 2.4.2
* Chore: Make Tunnel agent logs log.finer by default
* Skip sthandler in fjage.c for Windows
* Set TCP_NODELAY for TCPConnector sockets
* Run JLine LineReader in privileged context

## 2.4.1
* Adding new postMessage events WebShell

## 2.4.0
* Add Tunnel agent
* Add JSON serialization for Instant and Duration classes
* Allow extending the JSON serialization with custom TypeAdapterFactories
* Chore: refine some logging

## 2.3.0
* Bugfix: Avoid race condition when creating store folder
* Bugfix: Avoid DNS lookups when accepting new WebSocket connections
* Bugfix: Close WebSocket connections once they are dead
* Log some WebSocket errors at info level instead of warn
* Make WebSocket max message size configurable

## 2.2.0
* Make Jetty publish `.mjs` files with MIME type `application/javascript`.

## 2.1.1
* Bugfix: Fixed ConsoleShell to properly handle cursor keys at the start of a line
* Bugfix: Fixed Web shell dark/light mode toggle

## v2.1.0

* Moved to using UUID7 for message IDs
* Added Shell command history and completion
* Fixed agent name check to follow gateway naming guidelines

## v2.0.1

* Added support for maps/arrays in GenericValue
* Added ability to list connections

## v2.0.0

* Changed `WebSocketConnector` to `WebSocketHubConnector`
* Added `WebSocketConnector` for direct WebSocket connections
* Changed names of SHELL message private attributes
* Changed `WebServer.add` methods to `WebServer.addStatic` and `WebServer.addHandler`

## ~~v1.15.2~~ (deprecated)

* Bugfix: Force webserver to sync files after writing

## ~~v1.15.1~~ (deprecated)

* Bugfix: Prevent setNextState() from resuscitating terminated FSMs
* Bugfix: Fix potential deadlock when using behavior timers

## ~~v1.15.0~~ (deprecated)

* Changed names of SHELL message private attributes (breaking for JSON shell message users)
* Add support for dynamic help text generated by agents using DOCUMENTATION service

## v1.14.0

* Added `Gateway.connected` property
* Added function to serve agent store and directory listing
* Improvements to Python and JS gateways
* Numerous bug fixes

## v1.13.0

* Handle generic map objects in JSON serialization
* Javascript improvements

## v1.12.3

* Javascript improvements
* Improved darkmode support
* Improved handling of parameter change notifications
* Fix broken tests

## v1.12.2

* Gateway improvements

## v1.12.1

* Use LONG_OR_DOUBLE parsing for JSON
* Change remote gateway naming to avoid use of "@"
* Get slave containers to update watch list to optimize network traffic

## v1.12.0

* Allow named params to match with param enums in get()
* Allow adding of contexts which accept file uploads
* Enable caching of uploaded files
* Minor documentation fixes

## v1.11.0

* Expose shellready variable in Javascript gateway
* Bugfix: Check if executor pool is shutdown before executing
* Bugfix: Avoid serialization of _jsoncache internal variable

## v1.10.5

* Performance improvement for JSON conversion by adding caching
* Bugfix: Jetty canonical path for symbol links

## v1.10.4

* Broken release

## v1.10.3

* Bug fixes

## v1.10.2

* Revert jSerialComm from v2.9.2 to v2.5.1 due to changes in JNI in jSerialComm causing difficulties in sandboxed JVMs

## v1.10.1

* Bug fix in FSM behavior reenter() handling
* Bug fix in parameter name handling
* Fixes to web server and web resource handling

## v1.10.0

* Bug fixes
* Improved authentication API
* Added support for naming slave containers
* Added support for getting remote agent types
* Improved handling of named parameters in parameter display
* Changed default base 64 encoding threshold to 0

## v1.9.1

* Bug fixes
* Javascript nodejs support
* Support for startup sync to remote containers
* Improved handling of base64 encoding for arrays

## v1.9.0

* Authentication framework
* Bug fixes and version upgrades

## v1.8.0

* Java Lambda support
* Fluent API
* Add support for array parameter setting from lists
* Small bug fixes

## v1.7.0

* New [parameter API](https://org-arl.github.io/fjage/params.html)
* Experimental feature: `setYieldDuringReceive()` to allow other behaviors to execute while waiting for messages
* Behaviors now have priorities, allowing multiple conflicting MessageBehaviors to be active at one time
* JSON serialization/deserialization of messages is now part of public API
* Support for Windows in C gateway API
* Bug fixes in FSM implementation

## v1.6.5

* Javascript gateway bug fixes
* Fixed bug in PutFileReq, causing file overwrites to possibly end up with junk at end
* Fixed bug causing null fields in message to complain about bad JSON
* Fixed bug causing concurrent modification exception during intermittent Javscript gateway connection
* Fixed bug causing an harmless null pointer expection during termination

## v1.6.4

* Bug fix related to behaviors added from a different thread
* Jetty version update

## v1.6.3

* Added null checks in connector streams
* Fixed encoding for unicode strings
* Aligned Javascript API to other language APIs
* Added support to FilePutReq to write file in chunks (append file)

## v1.6.2

* Bug fixes in C, Javascript and Python gatways
* Bug fixes in shell agent, and handling of ANSI sequences
* Minor performance fixes
* Added method to access currently running web servers

## v1.6.1

* Minor fixes in fjagepy
* Minor hterm fixes for compatibility with Firefox

## v1.6

* New persistence API
* Improved consistency of Gateway API
* New Julia gateway
* Refactoring of connector and shell framework
* Minor changes to core API for consistency
* UI enhancements, bug fixes, performance improvements

## v1.5.1

* Major improvements to shell agent for usability, support for user input, clickable URLs, etc
* Performance and visual improvements to web shell
* Small improvements to logging
* Changed JSON encoding of java.util.Date to epoch UTC timestamp for remote protocol
* Improved Gateway implementation to allow for effective extending
* Added fjage.js regression tests
* Updated fjagepy for compatibility with fjage 1.5
* Several bug fixes

## v1.5

* New connectors framework for better integration with websockets, RS232, etc
* New framework for shell extensions and shell documentation
* New Javascript API for access from web browsers
* Improved C and Python APIs
* Use of Travis CI for continuous integration & regression testing
* Use of ReadTheDocs for hosting developer's documentation
* Various bug fixes
