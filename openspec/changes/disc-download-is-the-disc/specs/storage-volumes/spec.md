## MODIFIED Requirements

### Requirement: Work area
Each volume SHALL have a work area at its top, `.axis-work`, made by the daemon through a write guard without following links, which is the only place temporary and trial files of conversions, DVD titles being assembled for an import (`disc-<title>-<attempt>.tmp`), and a checked DVD title that an import takes from there because its download is the disc folder itself (`disc-<title>-<attempt>.mkv`, given that name within the work area without replacing a file), are written. A DVD title's output SHALL count as accounted for while its import is open (waiting, running or blocked) and its title is being assembled, checked, or waits to be moved, and so SHALL its `.mkv` name while its import is open and its title is checked or placed there; the output SHALL be removed by the import when its title fails or its import is dismissed; otherwise it is a leftover (such as the `.mkv` name a hardlink into the library leaves, once the import is done, which the tidy job removes after the grace time while the library's file stays). Its leftovers SHALL be shown with their sizes.

#### Scenario: Created on first use
- **WHEN** a conversion first needs a volume's work area, or an import first hands a DVD title of a download on that volume to a worker
- **THEN** it is created at the volume's top with access for its owner only

#### Scenario: A link in its place
- **WHEN** the work area's name exists as a symbolic link or a non-directory
- **THEN** it is not used and conversion on that volume is refused

#### Scenario: A title being assembled is not a leftover
- **WHEN** the tidy job lists a work area that holds the output of a DVD title an import is assembling
- **THEN** it is not listed as a leftover and not removed

#### Scenario: A dismissed import's title is
- **WHEN** an import is dismissed while its title's output is in the work area
- **THEN** the output is removed, or, where a job still writes it, left to the tidy job as a leftover

#### Scenario: A title imported from the work area
- **WHEN** the tidy job lists a work area that holds `disc-<title>-<attempt>.mkv` of an import that is open
- **THEN** it is not listed as a leftover and not removed

#### Scenario: Its second name after the import
- **WHEN** such a title was imported by a hardlink, and the import is done
- **THEN** the tidy job lists the work area's name as a leftover of Axis's and removes it after the grace time, and the library's file stays
