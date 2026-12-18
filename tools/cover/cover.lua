-- Stages the README screenshot. Used by tools/cover/make_cover.sh with a
-- throwaway HexChat config and jhover-debug.so; see that script.
hexchat.register("jhover-cover", "1", "stage the jhover README screenshot")

local port = os.getenv("COVER_PORT") or "16667"
local out = os.getenv("COVER_OUT") or "cover.png"
local word = os.getenv("COVER_WORD") or "食べられなかった"
local w = os.getenv("COVER_WIDTH") or "1280"
local h = os.getenv("COVER_HEIGHT") or "680"

hexchat.hook_timer(1000, function()
  hexchat.command("jhover resize " .. w .. " " .. h)
  hexchat.command("server -insecure 127.0.0.1 " .. port)
  return false
end)

-- join once registered (the fake server sends 422 "no MOTD" right after 001)
hexchat.hook_server("422", function()
  hexchat.command("join #nihongo")
  hexchat.hook_timer(3000, function()
    hexchat.command("jhover resize " .. w .. " " .. h)
    return false
  end)
  hexchat.hook_timer(4000, function()
    hexchat.command("jhover cover " .. word .. " " .. out)
    hexchat.command("killall")
    return false
  end)
  return hexchat.EAT_NONE
end)
