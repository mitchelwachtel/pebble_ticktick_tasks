# TickTick Lists for Pebble

Up/Down scrolls. Select checks off the highlighted task. Hold Select to switch lists.
In the list picker, hold Select to make the highlighted list the one that opens first.
Hold Up and speak to add a task to the current list (not on the original Pebble or Pebble Steel, which have no microphone).
On an empty list or error message, Select reloads.

## Install (CloudPebble)
1. Go to https://cloudpebble.repebble.com, choose Import > Upload Zip, and pick ticktick-pebble.zip.
2. Check that Dependencies lists `@rebble/clay` `^1.1.0` (add it if not).
3. Enable the Developer Connection in the Pebble phone app, then Build & Run > Phone.

## Set up
1. In the TickTick web app: avatar > Settings > Account > API Token. Create one.
2. In the Pebble phone app, open the settings for TickTick Lists, paste the token, and Save.

The token stays on your phone. Treat it like a password.

## Limits
- Needs the phone connected with internet access (no offline mode).
- Shows the first 60 tasks of a list, in TickTick's custom order.
- Checklist sub-items inside a task are not shown.
