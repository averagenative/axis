## ADDED Requirements

### Requirement: The providers' language and region follow the installation
TMDb's language and region and TheTVDB's language SHALL follow the installation's region and wanted languages while they are not set by hand (see the `region` capability), and the requests a provider makes SHALL carry the values in effect at the time of the request.

#### Scenario: A request after a change
- **WHEN** the wanted languages change from English to German with the region Germany, and a movie's record is fetched from TMDb after it
- **THEN** the request carries `language=de-DE` and, on a list, `region=DE`
