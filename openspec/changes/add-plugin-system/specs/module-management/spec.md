## ADDED Requirements

### Requirement: Plugins are not modules
A plugin SHALL NOT register a module, a migration, a route or a job handler. The module that shows the plugins' pages SHALL be required, since it is how a plugin is stopped.

#### Scenario: The Plugins module
- **WHEN** an administrator tries to disable the module Plugins
- **THEN** it is refused
