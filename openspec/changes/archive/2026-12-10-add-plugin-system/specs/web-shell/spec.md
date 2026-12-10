## MODIFIED Requirements

### Requirement: Dashboard
The daemon SHALL serve a dashboard at `/` showing the daemon version and the registered modules, and what active plugins give it to show, as text.

#### Scenario: Dashboard lists modules
- **WHEN** a logged-in user requests `/`
- **THEN** the page shows the version and the name of each registered module

#### Scenario: A plugin gives markup
- **WHEN** a plugin gives text with tags, or a link that leads outside Axis
- **THEN** the tags are shown as text, the link is left out, and the page's security headers are as they are without plugins
