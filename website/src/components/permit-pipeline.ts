// The permit-logic diagram as data.
//
// Every rule the SQL applies is described here once; permits.astro walks this
// model and renders it. Adding or restyling a step means editing this file or
// the CSS, never both. `gate` keys match the `gate` column of
// public/projects/permits/permits_counts.csv, which the Pi rewrites hourly — that is how
// a row gets its live count badge.

/** Operator tone. Drives the chip color; see the --op-* custom properties. */
export type OpTone = 'in' | 'like' | 'eq' | 'is' | 'gt';

/** Outcome tone. Drives the result color; see the --res-* custom properties. */
export type ResultTone =
  | 'null'     // row is nulled out of the result set
  | 'exclude'  // row is dropped by the WHERE clause
  | 'classify' // a value is rewritten / inferred
  | 'enrich'   // a value is augmented
  | 'dedup'    // row is removed by ROW_NUMBER()
  | 'pending'; // condition continues into the next clause

export interface Operator {
  name: string;
  tone: OpTone;
}

export interface Result {
  text: string;
  tone: ResultTone;
}

/**
 * A qualifying clause hanging off a rule — rendered the same way an AND group
 * is: a label block anchoring an indented member beneath the rule, rather than
 * trailing along the rule's own band.
 */
export interface Clause {
  label: string;
  value: string;
}

/** One `subject OP object -> result` line. */
export interface RuleNode {
  kind: 'rule';
  subject: string;
  op: Operator;
  /** Right-hand side of the comparison. Omitted when the operator is unary. */
  object?: string;
  result: Result;
  /** Key into permits_counts.csv. Omitted when a row has no count of its own. */
  gate?: string;
  /** Values revealed when the row is expanded. */
  drawer?: string[];
  /** Qualifying clause, e.g. a partition spec. Rendered below the rule. */
  clause?: Clause;
}

/**
 * Two or more rules that must all hold. The leading members carry a 'pending'
 * result and only the final member resolves, which is why the group is one
 * node rather than a run of sibling rules.
 */
export interface AndGroupNode {
  kind: 'and';
  rules: RuleNode[];
}

export type PipelineNode = RuleNode | AndGroupNode;

/**
 * A CTE and its rules. `id` is the collapse target, so it must stay stable and
 * unique; `note` is the qualifier shown after the CTE name.
 */
export interface PipelineSection {
  id: string;
  cte: string;
  note?: string;
  nodes: PipelineNode[];
}

/** Bookends drawn above and below the sections. */
export const PIPELINE_ENTRY = 'Permit';
export const PIPELINE_EXIT = 'Complete';

export const PIPELINE: PipelineSection[] = [
  {
    id: 'type-dofw-null',
    cte: 'CTE_TypeandDofWNull',
    nodes: [
      {
        kind: 'rule',
        subject: 'Type',
        op: { name: 'IN', tone: 'in' },
        object: '(Various Entries)',
        result: { text: 'NULL', tone: 'null' },
        gate: 'excluded_permit_type',
        drawer: [
          'Alteration',
          'Alter Revision',
          'New Revision',
          'Other',
          'Correct Violation',
          'Fire Insurance Escrow',
          'Fire Repair',
          'Accessory/Utility Structure',
          // A foundation permit delivers no dwelling units — the superstructure
          // permit that follows it does, and carries the same unit count. Left
          // in, a phased project is counted once per phase (2121 Cass Ave: 313
          // units on both a Feb foundation permit and a Jul new-construction
          // permit), and a bare pad is credited with dwellings it will never
          // have (12200 Ward St: 7).
          'Foundation Only',
        ],
      },
      {
        kind: 'rule',
        subject: 'DofW',
        op: { name: 'LIKE', tone: 'like' },
        object: '(Various Strings)',
        result: { text: 'NULL', tone: 'null' },
        gate: 'excluded_dofw_pattern',
        drawer: [
          "'%fire alarm%'",
          "'%Add Additional R-1 Occupancy/Use of Hotel%'",
          "'%Exterior/interior alterations...as per plans%'",
          "'%Change of Occupancy/Use to Restaurant%'",
        ],
      },
    ],
  },
  {
    id: 'use-fix',
    cte: 'CTE_UseFix',
    nodes: [
      {
        kind: 'rule',
        subject: 'New_use',
        op: { name: 'IN', tone: 'in' },
        object: '(Non-Residential List)',
        result: { text: 'NULL', tone: 'null' },
        gate: 'excluded_use_nonresidential',
        drawer: [
          'Office', 'Retail', 'Urban Garden', 'Urban Gardens',
          'Restaurant', 'Church', 'Warehouse', 'Hotel',
          'Telecom Facility', 'Bank', 'Education', 'Garage',
          'Community Garden', 'Urban Agriculture', 'Child Care Center',
          'Vacant Land', 'School', 'Cell Tower', 'Nail Salon',
          'DANCE STUDIO', 'Pool Hall', 'LAUNDROMAT', 'Artist Studio',
          'City Park', 'Dental Clinic', 'Dental Office',
          'Fast-Food Restaurant', 'Marijuana Grower Facility',
          'Same / No change', 'No Change', 'same',
          '+ see full SQL exclusion list',
        ],
      },
      {
        kind: 'rule',
        subject: 'New_use',
        op: { name: 'LIKE', tone: 'like' },
        object: '(Townhouse Variants)',
        result: { text: "'Townhouse'", tone: 'classify' },
        gate: 'classified_townhouse',
        drawer: [
          "'%townhouse%'",
          "'%town house%'",
          "'%town home%'",
          "'Townhouse (Condominium)'",
        ],
      },
      {
        kind: 'rule',
        subject: 'ZD',
        op: { name: 'EQUALS', tone: 'eq' },
        object: 'R1',
        result: { text: "'Single_or_Two_Family_House'", tone: 'classify' },
        gate: 'classified_sf_zd_r1',
      },
      {
        kind: 'rule',
        subject: 'ZD',
        op: { name: 'EQUALS', tone: 'eq' },
        object: 'R2',
        result: { text: "'Single_or_Two_Family_House'", tone: 'classify' },
        gate: 'classified_sf_zd_r2',
      },
    ],
  },
  {
    id: 'unit-filter',
    cte: 'CTE_UnitFilter',
    nodes: [
      {
        kind: 'rule',
        subject: 'ZD',
        op: { name: 'EQUALS', tone: 'eq' },
        object: 'R1-Single-Family Residential',
        result: { text: 'Units = 1', tone: 'classify' },
        gate: 'unit_inferred_R1',
      },
      {
        kind: 'rule',
        subject: 'ZD',
        op: { name: 'EQUALS', tone: 'eq' },
        object: 'R2-Two-Family Residential',
        result: { text: 'Units = 2', tone: 'classify' },
        gate: 'unit_inferred_R2',
      },
      {
        kind: 'and',
        rules: [
          {
            kind: 'rule',
            subject: 'New_use',
            op: { name: 'EQUALS', tone: 'eq' },
            object: 'Townhouse',
            result: { text: '-|', tone: 'pending' },
          },
          {
            kind: 'rule',
            subject: 'Units',
            op: { name: 'EQUALS', tone: 'eq' },
            object: '1',
            result: { text: 'Units = 1', tone: 'classify' },
            gate: 'unit_inferred_townhouse',
          },
        ],
      },
      {
        kind: 'and',
        rules: [
          {
            kind: 'rule',
            subject: 'DofW',
            op: { name: 'LIKE', tone: 'like' },
            object: "'%rehab % unit%'",
            result: { text: '-|', tone: 'pending' },
          },
          {
            kind: 'rule',
            subject: 'Units',
            op: { name: 'IS', tone: 'is' },
            object: 'NULL',
            result: { text: 'Units = [extracted integer]', tone: 'classify' },
            gate: 'unit_inferred_rehab_dofw',
          },
        ],
      },
      {
        kind: 'rule',
        subject: 'Units',
        op: { name: 'GREATER THAN', tone: 'gt' },
        object: '1999',
        result: { text: 'NULL', tone: 'null' },
        gate: 'excluded_units_over_cap',
      },
      {
        kind: 'rule',
        subject: 'Units',
        op: { name: 'EQUALS', tone: 'eq' },
        object: '0',
        result: { text: 'NULL', tone: 'null' },
        gate: 'excluded_units_zero',
      },
      {
        kind: 'rule',
        subject: 'Units',
        op: { name: 'IS', tone: 'is' },
        object: 'NULL',
        result: { text: 'NULL', tone: 'null' },
        gate: 'excluded_units_null',
      },
      {
        kind: 'rule',
        subject: 'Units',
        op: { name: 'IS', tone: 'is' },
        object: "' '",
        result: { text: 'NULL', tone: 'null' },
        gate: 'excluded_units_blank',
      },
    ],
  },
  {
    id: 'address-fix',
    cte: 'CTE_AddressFix',
    nodes: [
      {
        kind: 'and',
        rules: [
          {
            kind: 'rule',
            subject: 'New_use',
            op: { name: 'EQUALS', tone: 'eq' },
            object: 'Townhouse',
            result: { text: '-|', tone: 'pending' },
          },
          {
            kind: 'rule',
            subject: 'Units',
            op: { name: 'EQUALS', tone: 'eq' },
            object: '1',
            result: { text: '-|', tone: 'pending' },
          },
          {
            kind: 'rule',
            subject: 'DofW',
            op: { name: 'LIKE', tone: 'like' },
            object: "'%AKA%'",
            result: { text: 'Address + AKA alias appended', tone: 'enrich' },
            gate: 'enriched_aka_address',
          },
        ],
      },
    ],
  },
  {
    id: 'dedup-where',
    cte: 'CTE_Dedup',
    note: 'WHERE clause (null check)',
    nodes: [
      { kind: 'rule', subject: 'ParcelID', op: { name: 'IS', tone: 'is' }, object: 'NULL', result: { text: 'Exclude', tone: 'exclude' }, gate: 'excluded_null_parcelid' },
      { kind: 'rule', subject: 'Current',  op: { name: 'IS', tone: 'is' }, object: 'NULL', result: { text: 'Exclude', tone: 'exclude' }, gate: 'excluded_null_current' },
      { kind: 'rule', subject: 'New_use',  op: { name: 'IS', tone: 'is' }, object: 'NULL', result: { text: 'Exclude', tone: 'exclude' }, gate: 'excluded_null_newuse' },
      { kind: 'rule', subject: 'Permit',   op: { name: 'IS', tone: 'is' }, object: 'NULL', result: { text: 'Exclude', tone: 'exclude' }, gate: 'excluded_null_permit' },
      { kind: 'rule', subject: 'Ad',       op: { name: 'IS', tone: 'is' }, object: 'NULL', result: { text: 'Exclude', tone: 'exclude' }, gate: 'excluded_null_ad' },
      { kind: 'rule', subject: 'Units',    op: { name: 'IS', tone: 'is' }, object: 'NULL', result: { text: 'Exclude', tone: 'exclude' }, gate: 'excluded_null_units' },
      { kind: 'rule', subject: 'DofW',     op: { name: 'IS', tone: 'is' }, object: 'NULL', result: { text: 'Exclude', tone: 'exclude' }, gate: 'excluded_null_dofw' },
    ],
  },
  {
    id: 'dedup-partition',
    cte: 'CTE_Dedup',
    note: 'ROW_NUMBER() partition',
    nodes: [
      {
        kind: 'rule',
        subject: 'New_use',
        op: { name: 'EQUALS', tone: 'eq' },
        object: 'Single_or_Two_Family_House',
        clause: { label: 'partition by', value: 'ParcelID' },
        result: { text: 'DEDUP', tone: 'dedup' },
        gate: 'excluded_duplicate',
      },
      {
        kind: 'rule',
        subject: 'ELSE',
        op: { name: 'PARTITION BY', tone: 'eq' },
        object: 'Units | Floors | Fee | CEC | SD | Ad',
        result: { text: 'DEDUP', tone: 'dedup' },
      },
    ],
  },
];

/** Every gate key the diagram can display a count for. */
export const PIPELINE_GATES: string[] = PIPELINE.flatMap((section) =>
  section.nodes.flatMap((node) =>
    node.kind === 'and'
      ? node.rules.map((rule) => rule.gate)
      : [node.gate]
  )
).filter((gate): gate is string => Boolean(gate));
