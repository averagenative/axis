## ADDED Requirements

### Requirement: A setting the deployment gives
A setting declared as one the deployment may give (so far `convert.on_this_server`, from `AXIS_CONVERT_ON_THIS_SERVER` or the configuration file's `[convert] on_this_server`) SHALL, when given, win over a value stored on the Settings page, which stays stored and is not used. The Settings page SHALL show the given value and what gives it, and SHALL NOT change it; a submission of it SHALL be refused, naming what gives it. A given value SHALL be checked as a submission is, and one that is not valid SHALL stop the daemon's start, naming where it came from.

#### Scenario: Given off
- **WHEN** `AXIS_CONVERT_ON_THIS_SERVER=false` and the page stores it on
- **THEN** the setting is off, and the page says that `AXIS_CONVERT_ON_THIS_SERVER` gives it and that it cannot be changed there

#### Scenario: Not a value
- **WHEN** `AXIS_CONVERT_ON_THIS_SERVER=maybe`
- **THEN** the daemon does not start, and says that `AXIS_CONVERT_ON_THIS_SERVER` is not on or off
