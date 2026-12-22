SpiceTools
==========
This is a loader for various arcade games developed by 573.
The project is using CMake as it's build system, with a custom build
script for making packages ready for distribution and to keep it easy
for people not knowing how to use CMake.

## Building/Distribution

We're currently using Arch Linux for building the binaries.
You'll need:
- MinGW-64 packages (can be found in the AUR)
- bash
- git
- zip

For any other GNU/Linux distributions (or Windows lol), you're on your
own.

To build the project, run:

    $ ./build_all.sh

## Build Configuration

You can tweak some settings at the beginning of the build script. You
might want to modify the paths of the toolchains if yours differ or set
`INCLUDE_SRC=0` to skip the source archive.

If you're not using an IDE and want to run the build script from command
line manually each time you make a change, you can set CLEAN_BUILD to 0
so it will only compile what's needed. When modifying the resources you
should build from scratch, since CMake isn't able to track changes of
those files (e.g. changelog.txt, licenses.txt).

You can put your custom build script under "build_all.local.sh" if you
don't want git to track the changes you made to the build settings.

## Builds with debug symbols

For DWARF symbols, pass `-r` (optimized) or `-d` (Debug) to `./build_all.sh`
or `build_docker.bat` on Windows. Add `-n` to skip ZIP creation.

Windows PDB generation requires cv2pdb and Microsoft's PDB writer libraries,
available through Visual Studio Build Tools. The Docker build itself does not
require these tools.

Extract the [cv2pdb release](https://github.com/rainers/cv2pdb/releases)
to `external\cv2pdb` so that `external\cv2pdb\cv2pdb.exe` exists.
Both commands build with Docker and convert symbols on Windows without Wine or ZIP creation:

- `build_with_pdb.bat` builds optimized executables with release flags but without LTO.
- `build_with_pdb.bat -d` builds Debug executables with assertions enabled.

## API

SpiceTools is providing a TCP/JSON based API. You can enable it with the
`-api [PORT]` option. It's recommended to also set a password with
`-apipass [PASS]`.

The protocol is meant to be simple, easy to use and with few overhead.
To connect to the API, just open a TCP connection to the host computer
at the specified port.
To make a request you write the UTF-8 encoded JSON contents to the
socket. To mark the end of the request, you need to terminate the JSON
string with `0x00`. The server returns its answer on the same way,
UTF-8 encoded JSON terminated with NULL.

To save space, by default the JSONs are without whitespace. To enable
pretty printing, use `-apipretty`.

If you want to test the API server without running a game, you can
run it headless via `-apidebug`.

If a password is specified, both request and response are encrypted
using RC4 with the key being the password encoded in UTF-8.
While only providing weak security when the password is static,
it's simple to implement and requires no authentication protocol.
The password is also able to change dynamically, see
`control.session_refresh()` for details.

If you don't want to worry about all the details, you can just use one
of the supplied libraries (check /api/resources). There's also a little
remote control GUI available for python.

### WebSocket
SpiceTools opens a WebSocket server on the specified port plus one.
That means if the API is on 1337, the WebSocket server will be on 1338.
The protocol is the very same as for the normal API, but instead of
directly sending the data over TCP you need to send binary datapackets.
The included dart spiceapi library also has a WebSocket implementation.

### Example Call
This example inserts the a card into P1's reader slot.
If you need more examples, you can check the example code.

#### Request
```JSON
{
  "id": 1,
  "module": "card",
  "function": "insert",
  "params": [0, "E004010000000000"]
}
```
#### Response
```JSON
{
  "id": 1,
  "errors": [],
  "data": []
}
```

### Modules

For the sake of simplifying this documentation, I will describe functions
as if they were called via a normal programming language. That means,
besides `module`/`function` needing to be set accordingly, the `params` field
must contain all the parameters described below. Some of them are optional.
The returning data will always be in the `data` field of the response.

Errors will be reported as strings in the `errors` field. Sometimes, you can
receive more than one error. The error messages may be changed/improved in the
future, so you shouldn't rely on them. If the error list is empty, the function
executed successfully.

The `id` of the response will always match the `id` of the request. The API
server itself doesn't expect any logic of your ID choices, however you can use
them to make sure your answers aren't arriving out of order. Currently it
doesn't matter since the TCP protocol doesn't allow for out of order data,
however this may change when/if support for UDP is being introduced. The only
restriction is that the ID has to be a valid 64-bit unsigned integer.

#### Capture
- get_screens()
  - returns the screen numbers the game has registered for capture
- get_jpg(screen: uint, quality: uint, divide: uint)
  - returns the timestamp, width, height and base64 encoded JPEG of one screen
  - all parameters are optional and default to screen 0, quality 70, divide 1
  - divide shrinks the image by that factor before encoding
- get_streams()
  - returns a dict describing the HTTP video stream, or no data at all when
    `-apistream` is not enabled and there is nothing to describe
  - `port` is the stream server port
  - `formats` lists the wire formats this build serves, each with a `name`
    (`h264` or `mjpeg`) and the `path` to request them on
  - `screens` lists every capturable screen with its `width`, `height`, and
    `busy`

#### Card
- get_cards()
  - returns the current card ID and source for each active card reader
  - each entry contains `index`, `card_id`, and `source`
  - `source` is `file` or `override`
  - file entries also contain `file_name`, without the full configured path
  - `-card0` and `-card1` overrides do not contain `file_name`
  - this function only works when an API password is configured
- insert(index: uint, card_id: hex)
  - inserts a card which gets read by the emulated card readers for the game
  - index has to be either 0 (for P1) or 1 (for P2)
  - card_id has to be a valid 16-character hex string

#### Coin
- get()
  - returns the amount of unprocessed coins in queue
  - not equal to the amount of coins shown ingame since the game may drain it
- set(amount: int)
  - sets the amount of coins in queue for the game to process
- insert(amount: int)
  - adds the amount to the coins in queue
  - amount is optional and defaults to 1
- blocker_get()
  - returns the current coin blocker state (false: open, true: closed)

#### Info
- avs()
  - returns a dict including the AVS model, dest, spec, rev and ext
- launcher()
  - returns a dict including the version, compile date/time, system time and
    the arguments used to start the process
- memory()
  - returns a dict including total, total used and bytes used by the process
    for both physical and virtual RAM

#### Keypads
For all functions in this module, the keypad parameter must be
either 0 (for P1) or 1 (for P2). Accepted keypad characters are "0" to "9" for
the single digit numbers, "A" for the double zero and "D" for the decimal key.
- write(keypad: uint, input: str)
  - writes all characters in input sequentially to the keypad
  - this should be used for things like PIN input
- set(keypad: uint, key: char, ...)
  - clears all overrides, then applies each given key as override
  - if a key is overridden, it shows up as pressed in-game
- get(keypad: uint)
  - returns all pressed keys of the specified keypad

#### Analogs/Buttons/Lights
All of those three modules have equally named methods for you to call.
- read()
  - returns an array of state objects containing name, state and a bool
  - the bool indicates if the object is active (e.g. the button was overridden)
- write([name: str, state: float], ...)
  - applies the states as an override value
  - the device binding via the config will be ignored while an override is set
  - if an override value is set, the object will be marked as active
- write_reset([name: str], ...)
  - removes the override value from the objects specified by name
  - if no names were passed, all overrides will be removed

##### Additional API for lights
- read(name: string, ...)
  - same as read(), but you can specify light names
- write_reset(name: str, ...)
  - same as write_reset(), but it accepts a flat list of strings

#### Touch
- read()
  - returns an array of state objects containing id, x and y
- write([id: uint, x: int, y: int], ...)
  - adds the given touch points having an unknown ID
  - overrides old touch points when the ID matches
- write_reset(id: uint, ...)
  - removes the touch points matching one of the given IDs

#### Control
This module only functions if a password is being used to communicate,
with the single exception of session_refresh().
- raise(signal: str)
  - raises a signal to the current process
  - signal is a string and must be one of the following values:
    "SIGABRT", "SIGFPE", "SIGILL", "SIGINT", "SIGSEGV", "SIGTERM"
  - the signal will be raised while the message is being processed
- exit(code: int)
  - code is optional and defaults to 0
  - the process will end while the message is being processed
- restart()
  - spawns a new instance with the same arguments as passed to the main executable
- session_refresh()
  - generates a new secure password and applies it after the response
  - can be used to increase the security by using the password as some kind of
    session token
  - recommended to call directly after connecting and once in a while for
    persistent connections
- shutdown()
  - tries to force shutdown the computer
- reboot()
  - tries to force reboot the computer

#### Memory
This module only functions if a password is being used to communicate.
All offsets are specified in file offsets of the corresponding `dll_name`,
which also means that your hex edits are applicable directly.
- write(dll_name: str, data: hex, offset: uint)
  - writes the bytes in data to the specified offset
- read(dll_name: str, offset: uint, size: uint)
  - reads bytes starting from offset and returns it
- signature(dll_name: str, signature: hex, replacement: hex, offset: uint,
            usage: uint)
  - tries to find the signature in the module's memory
  - unknown bytes are masked out via "??" (e.g. "75??90????74")
  - masking out bytes works for both the signature and the replacement
  - offset is the byte difference between the offset of the found signature and
    the offset where the replacement data gets written to
  - usage is the number of the result being used for replacement, starting at 0
  - returns the offset where the replacement data gets written to
  - the replacement string can be empty, so you can only get the address of the
    signature while not actually replacing anything

#### IIDX
- ticker_get()
  - returns a string of the characters displayed on the 16 segment display
- ticker_set(text: str)
  - sets the contents of the 16 segment display and disables writes from game
- ticker_reset()
  - re-enables writes from game
- tapeled_get(name: str, ...)
  - returns a list containing a dict of the current tape LED states. The dict keys are:
    - `Stage Left`
    - `Stage Right`
    - `Cabinet Left`
    - `Cabinet Right`
    - `Control Panel Under`
    - `Ceiling Left`
    - `Title Left`
    - `Title Right`
    - `Ceiling Right`
    - `Touch Panel Left`
    - `Touch Panel Right`
    - `Side Panel Left Inner`
    - `Side Panel Left Outer`
    - `Side Panel Left`
    - `Side Panel Right Outer`
    - `Side Panel Right Inner`
    - `Side Panel Right`

#### SDVX
- tapeled_get(name: str, ...)
  - returns a list containing a dict of the current tape LED states. The dict keys are:
    - `Title`
    - `Upper Left Speaker`
    - `Upper Right Speaker`
    - `Left Wing`
    - `Right Wing`
    - `Control Panel`
    - `Lower Left Speaker`
    - `Lower Right Speaker`
    - `Woofer`
    - `V Unit`

#### LCD
- info()
  - returns information about the serial LCD controller some games use

#### Resize
- image_resize_enable(enable: bool)
  - enables or disables image resize state
- image_resize_set_scene(scene: int)
  - sets the active scene for image resize state; set to 0 to disable resize

## Video Stream

Separate from the JSON API, spice can serve the mirrored screen as a video
stream over plain HTTP. Enable it with `-apistream`. It listens on the API port
plus two, in the same way the WebSocket server uses the API port plus one, so
`-api 1337` puts the stream on 1339. This means `-api` has to be enabled too.

Rather than working the port out, clients should ask the JSON API for it with
`capture.get_streams()`, which also reports which of the formats below this
build serves, the size of each screen and whether one is already taken.

Two formats are served:

    http://host:1339/stream.mjpg    JPEG frames, multipart/x-mixed-replace
    http://host:1339/stream.h264    H.264 annex-b, no container

All accept the same optional query parameters:

- `screen` - which screen to mirror, 0-3. Defaults to the subscreen when the
  game has one, otherwise the main screen.
- `fps` - frames per second, 1-60. Default 30.
- `q` - quality, 1-100. Default 70. This is the JPEG quality for `stream.mjpg`
  and is mapped onto the H.264 rate factor for `stream.h264`, so the same number
  does not mean the same thing for both.

For example:

    http://host:1339/stream.h264?screen=1&fps=30&q=70

See the wiki for format tradeoffs, latency tuning, testing commands and client
notes.

The stream is view only. Touch and other input still go through the JSON API,
so a companion app needs both. There is no authentication on the stream port -
anyone who can reach it can watch the screen.

WinXP builds have no video stream. Neither encoder is compiled in, so nothing
listens on the stream port even with `-apistream`, `capture.get_streams()`
returns no data, and the JSON API's JPEG screen capture is unavailable for the
same reason.

## Native wrapper libraries
Spicetools provides wrapper libraries in: Arduino, C++, Dart, and Python.
Python is the only one that is fully spec compliant.
Other libraries may be missing features and contain bugs; please feel free to
contribute code to fill the gaps if you work on a project using these libraries.

## Spice SDK (for DLL hooks / plugins)

As an alternative to Spice API, Spice SDK is available.

This is a flat C, header-only library that can be included in your DLL. Once
initialized, you can call directly into helper routines provided by Spicetools
executable, making low-latency and high-throughput interactions possible.

Check the documentation on the wiki for more details.

## License
Unless otherwise noted, all files are licensed under the GPLv3.
See the LICENSE file for the full license text.
Files not originating from this project should be placed in "external",
they each have their own license.

###### What that means for you
- If you want to distribute the binaries, you'll have to include the
  sources, otherwise you're violating the GPL.
- If you want to merge some of this project's code into similar
  software, that software has to be put under the GPL as well.
  You'll probably have to modify a lot anyways, so you can just use the
  source as some kind of documentation.

Hi