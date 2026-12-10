## ADDED Requirements

### Requirement: The held titles of a forgotten connection have a notice
While movies, or series, that were migrated through a connection that was forgotten since are held as brought or as downloading, and some of them are missing something monitored (a monitored movie without a file, a series with a monitored episode without a file), the page SHALL have one notice for the movies and one for the series under "Waiting for you", counted as a connection's notice is, linked to the step that starts them on the Migrate page. A title held because the app had a file Axis does not see SHALL NOT be counted, nor one that has its file.

#### Scenario: Forgotten with movies waiting
- **WHEN** a Radarr connection with 7 held monitored movies without a file is forgotten
- **THEN** a notice says 7 movies migrated from Radarr through a connection that was forgotten have no file and that Axis does not search for them until they are started, and links to "Start the held titles"; the connection's own notice is gone

#### Scenario: Started
- **WHEN** the held titles are started
- **THEN** the notice is gone at the next reading
