## Where the check is

The replace's confirmation (`axis_acquire_standing_fill()`) ran `stray_download()` only for an owner without parts, which is a film. A series reads the grabs in the way itself (`standing()`), but what `stray_download()` asks does not depend on that: a download of the owner's title, still at a client, that none of the owner's open grabs, or closed grabs with a removal that is pending or failed, follows. It now runs whenever at most one grab is in the way, for both. With several grabs in the way the page already offers nothing.

## Why the claim changes too

The check is true only if the module's claim refuses while the stray is there. A film's does (`other_live`). A series' claim looked at its episodes only, so it would have sent a new download beside the stray, and the check would have refused a replace that could have gone through. The series' `claim_check()` now also refuses (in flight) while the stray is there. The query is the same in the series' tables, in one place beside the claim.

## A season pack

One download of a pack has one grab, and that grab holds several episodes. The query asks about downloads, not episodes, so the pack is followed and is not a stray. Two downloads that overlap, one pack and one episode, are two downloads: the one that no grab follows is the stray.

## When nothing else is in flight

A film with a stray is in flight by its facts. A series has no such fact, so a confirmation with no grab in the way and a stray at a client says so in its own sentence (`preview->flying`), in the words of the film's check, and offers nothing.
