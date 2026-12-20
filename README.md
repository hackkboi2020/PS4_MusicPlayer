# Wave Player (PS4, OpenOrbis) v2.0

Music player for a jailbroken PS4 with a Mornye-style now-playing screen: blurred cover background, big cover, word-by-word synced lyrics.

## Servers
- **Mornye** (Link / "Add another Subsonic app"), **Navidrome** and other Subsonic / OpenSubsonic servers.
  In Mornye on your computer: Settings > Mornye on your phone > Add another Subsonic app. Enter the address (e.g. `192.168.1.20:47710`) and the API key. The address can omit `https://`; the app tries HTTPS first (Mornye uses a self-signed certificate, which is accepted).
  Without an API key, a username and password work too (stored only as a salted hash).
- **Jellyfin**: address, username, password.

## Playback
MP3 is streamed. FLAC, OGG Vorbis and WAV are downloaded then decoded on the console, with exact seeking. The app asks the server for MP3 first; if the server (e.g. Mornye without ffmpeg) sends the original file, it is decoded directly. AAC/M4A/Opus are not decodable on the console: enable conversion on the server.

## Lyrics
Mornye's own lyrics first (`getLyricsBySongId`, including its word timing), then Jellyfin's, then LRCLIB (artist, title, album, duration). Supports enhanced LRC word timing, duet voices (`v1:`/`v2:`, second voice right-aligned), backing vocals (`[bg:...]`), translations and romanization (L2 cycles them). Without word timing the words are estimated.

## Controls
Library: X open, Square shuffle all, Triangle now playing, Options server settings. Album: X play, Square shuffle album, O back.
Now playing: X pause, L1/R1 prev/next, Left/Right seek 10 s, Up/Down volume, Square shuffle, Triangle repeat, L2 translation, O back.

## Build
Push to GitHub, run the **build** workflow, download the `.pkg` artifact. Third-party: stb_image, stb_truetype, stb_vorbis (public domain), minimp3 (CC0), dr_flac, dr_wav (public domain / MIT-0), DejaVu Sans (free license, `assets/fonts`).
