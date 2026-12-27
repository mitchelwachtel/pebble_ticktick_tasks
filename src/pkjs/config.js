module.exports = [
  { type: 'heading', defaultValue: 'TickTick Lists' },
  { type: 'text', defaultValue: 'Create a token in the TickTick web app: your avatar > Settings > Account > API Token.' },
  {
    type: 'section',
    items: [
      { type: 'input', messageKey: 'Token', label: 'API token', attributes: { autocapitalize: 'off', autocorrect: 'off', spellcheck: false } },
      { type: 'input', messageKey: 'DefaultList', label: 'List to open first', defaultValue: 'Shopping' }
    ]
  },
  { type: 'submit', defaultValue: 'Save' }
];
