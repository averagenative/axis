## ADDED Requirements

### Requirement: The search box can be emptied
The search box SHALL offer a control named "Clear" inside its right end, shown only while the box holds text, that works without any script of Axis's own.

#### Scenario: Text typed into an empty box
- **WHEN** a person types in a box that the page came with empty, and uses the control
- **THEN** the box is empty again and no request is made

#### Scenario: A page that came with a query
- **WHEN** the results page was loaded with a query, and the person uses the control
- **THEN** the search page without a query is shown, with the kind and the library switch that were asked for
