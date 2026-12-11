# FrontLink report server

Problem reports (F8 in the game, or REPORT in the lobby) are always saved in the host's `out\frontlink_reports\`. With a
report server, the host's game also sends each report straight to the developer, so nobody has to send files.

This folder is that server: a Cloudflare Worker that stores reports in an R2 bucket. Cloudflare's free plan covers it
(R2: 10 GB free; a report is usually under 2 MB).

## Setting it up (once)

1. Create a free Cloudflare account at https://dash.cloudflare.com/sign-up and turn on R2 (R2 asks for a payment
   method even on the free tier; nothing is charged within it).
2. Install Node.js, then in this folder:

   ```
   npm install -g wrangler
   wrangler login
   wrangler r2 bucket create frontlink-reports
   wrangler secret put ADMIN_KEY        (type a long random password: it opens the list of reports)
   wrangler deploy
   ```

   `wrangler deploy` prints the address, e.g. `https://frontlink-reports.<you>.workers.dev`.
3. In `frontlink.ini` (the repository's, so every release has it):

   ```
   [report]
   upload_url = https://frontlink-reports.<you>.workers.dev/report
   ```

4. Optional: in the Cloudflare dashboard, R2 > frontlink-reports > Settings > Object lifecycle rules, delete objects
   after 90 days.

## Reading reports

Open `https://frontlink-reports.<you>.workers.dev/reports?key=<ADMIN_KEY>`, download a report, and drop it on
`tools/report_view.html`: every game's log side by side on the host's clock, with ping, loss, frame rate and how far
behind the host each player was.

## What a report holds

The note the player typed, each game's FrontLink version, the game build, and each game's log of the last minutes
(`[report] minutes`), cleaned on that player's own PC: passwords and keys, public IP addresses and Steam ids are taken
out. Players are asked before their log is sent (SEND / ALWAYS / NO), unless they reported the problem themselves.