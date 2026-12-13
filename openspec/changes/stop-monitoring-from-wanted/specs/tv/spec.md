## ADDED Requirements

### Requirement: Many episodes stop being monitored at once from Wanted
Wanted's Needs attention tab SHALL name each reason with its count, each a link to the tab with that reason alone (`reason=<kind>`), and SHALL show one series' episodes alone when its address names the series (`series=<id>`), saying which series and linking back to every series' without drawing a list of every series; the list's pages SHALL keep both. No tab SHALL grow by more than its tick boxes for this: a page of a hundred episodes on All SHALL stay as it was. For an administrator the tab, and the tab Waiting for Grab this one, SHALL be one plain form: a tick box on every row whose reason not monitoring ends (none on what is in flight), the button "Stop monitoring the selected", and with a reason chosen (on Waiting for Grab this one, always) the button "Stop monitoring all N that need attention for this reason", which carries the episodes the filter lists on every page (at most 500). Anyone else SHALL see the list with no form. A series' page whose episodes need attention SHALL link an administrator to that series' list. The post SHALL be an administrator's, with the CSRF check, SHALL name at most 500 episodes, and SHALL look at each again: it SHALL stop monitoring an episode only when it still needs attention for a reason that not monitoring ends (for the second button, the same reason), as its own tick box on the series' page does, whose history line names the person. It SHALL answer with a redirect back to the tab and its filters, whose notice says how many were changed and how many were left and why, and the Needs attention count SHALL follow.

#### Scenario: One series, one reason
- **WHEN** an administrator opens Needs attention for the reason "No destination" and one series of three episodes, and selects Stop monitoring all 3 that need attention for this reason
- **THEN** the three are not monitored, the series' history says "S01E01 not monitored by NAME." for each, the tab says no episode needs attention for this reason, and Needs attention counts one series fewer

#### Scenario: A viewer
- **WHEN** a user who is not an administrator opens the tab, or posts the form
- **THEN** the list shows no tick box and no button, and the post is refused with 403
