## MODIFIED Requirements

### Requirement: A film that needs attention says why and where
A film that needs attention SHALL say why in the words of its state, and its title page SHALL link that statement to what puts it right on the page (the box of what can be done, the settings card, the blocked import, the Downloads page or the Disks page, by the reason). The Movies list, in every view, and Wanted SHALL link the reason (and the list the state's mark) there; the dashboard SHALL say the most common reason after the count. A film that is not monitored SHALL NOT need attention for a reason about finding it (no destination, an offline destination, a profile that cannot be used, what its last search found): it SHALL be Wanted, "Not monitored", as an episode that is not monitored. What is in flight (an import that is blocked, a download left at its client) SHALL still need attention.

#### Scenario: The list
- **WHEN** a film's last search found one release and its profile rejected it
- **THEN** the Movies list's reason and Wanted's link to the box of what can be done on its page

#### Scenario: Not monitored
- **WHEN** a film whose last search was exhausted is no longer monitored
- **THEN** it is Wanted with "Not monitored", and Needs attention no longer counts it; a film that is not monitored whose import is blocked still needs attention

## ADDED Requirements

### Requirement: Many films stop being monitored at once from Wanted
Wanted's Needs attention tab SHALL name each reason with its count, each a link to the tab with that reason alone (`reason=<kind>`). For an administrator the tab SHALL be one plain form: a tick box on every row whose reason not monitoring ends (none on what is in flight), the button "Stop monitoring the selected", and with a reason chosen the button "Stop monitoring all N that need attention for this reason", which carries the films the page listed (at most 500). Anyone else SHALL see the list with no form. The post SHALL be an administrator's, with the CSRF check, SHALL name at most 500 films, and SHALL look at each again: it SHALL stop monitoring a film only when it still needs attention for a reason that not monitoring ends (for the second button, the same reason), through the film's own edit, whose history line names the person. It SHALL answer with a redirect back to the tab, whose notice says how many were changed and how many were left and why, and the Needs attention count SHALL follow.

#### Scenario: The ticked films
- **WHEN** an administrator ticks a film with no indexer, a film with no destination and a film whose import is blocked, and a film removed since, and selects Stop monitoring the selected
- **THEN** the first two are no longer monitored (the second still with no destination), each history says "Changed by NAME: not monitored.", and the notice says 2 were changed and 2 left: 1 for a blocked import, 1 removed

#### Scenario: Every one of a reason
- **WHEN** an administrator selects Stop monitoring all 3 that need attention for this reason on "Every acceptable release failed", and since the page was drawn one of them no longer needs attention and the last search of another found only rejected releases
- **THEN** only the third is changed, and the notice says 1 was changed and 2 left: 1 no longer needed attention, 1 needs attention for another reason now

#### Scenario: Refused
- **WHEN** a user who is not an administrator posts the form, or a post has no CSRF token, names no film, names more than 500, or is the second button without a reason
- **THEN** nothing changes and the answer is 403 or 400
