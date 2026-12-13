# Online and co-op

## Online play

Online play is on by default, on this project's own server: messages, bloodstains, ghosts, co-op, invasions and the
Pantheon in the Nexus, whose statues show the players at the top of each board.

- Setup asks for your **online name.** Change it, or turn online play off, in Settings > Network.
- Players of every supported version play together. RPCS3 players use other servers, so you won't meet them.
- A **matchmaking password**, so you meet only your friends.
- Show or hide other players' messages, bloodstains and ghosts.
- **Players you met** (Settings > Network): who helped you, who you helped and who invaded. Block a player so you
  never meet again, or report one to the server's admins. **Delete my data** deletes your name and what the server
  keeps about you.
- **World tendency:** **Yours only** (the default) changes only by what you do; **With the server's** mixes in other
  players' tendency, as the original does online.
- Players behind strict routers can still play together: when a direct connection fails, the session goes through
  the server, which passes the game's data on and keeps none of it.

What the server keeps about you is in the
[privacy note](https://github.com/JonathanDC64/Soulbrandt/blob/master/PRIVACY.md).

!!! note "Mods and online play"
    A mod that changes how the game plays keeps you offline, so you never meet players without it. Mods that only
    change the look or sound keep online play. See [Modding](../modding/index.md#online-play).

## Seamless co-op

Still being tested. Play the whole game with up to three friends in the host's world.

1. Open **Seamless co-op** in the menu, then **Host** or **Join.**
2. The host shares a **room code** (three groups of five characters); friends type or paste it. There are no summon
   signs.

Anyone with the code can join you and learn your internet address, so only share it with friends.

- Co-op keeps its own characters, apart from your normal ones, so your normal saves are never touched.
- Each player keeps their own character and progress: souls, items and key items picked up in the host's world go
  home with you, bosses you help kill count in your own world too, and every player gets a boss's full souls.
- **No port forwarding:** the server introduces the games, and they connect to each other directly. The game's data
  doesn't go through the server. When the host's router lets the game open a port itself, or the host gives a public
  address, the window also shows a **direct code**, which holds the host's internet address; keep that one private.
- **Free camera** (Settings > Controls > Camera) keeps online play and co-op on, so friends can use it together.
- **Mods** can be on in co-op. Before Host or Join, the game says how many are on and asks you to accept that they
  may cause problems. Everyone in the party should have the same mods.
- **Warp and Unstuck** (F1 > Seamless co-op): warp to another player, or go back to where you arrived in the area,
  with the same HP, souls and form, and no load. Not in or into a boss fight. The same page lists who's in the
  session, with each player's ping.
- **Configure** (or Settings > Network): how many players you host, the enemies' difficulty for the party, what
  happens when the host dies, and whether the others see your phantom glow, in which colour.

If someone drops out, send a report (F1 > Report an issue) from their game and from the host's: it includes a log of
the session.
