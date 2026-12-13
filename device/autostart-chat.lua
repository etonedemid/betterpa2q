
-- pa2q: chat apps start hidden and stay connected with their window closed
-- (Telegram closes to the invisible tray of pa2q-sni-watcher; Dissent's "Run
-- in Background" is on by default). Open them from the launcher as usual.
o.launch_on_start("Telegram -startintray")
o.launch_on_start("flatpak run so.libdb.dissent --gapplication-service")
