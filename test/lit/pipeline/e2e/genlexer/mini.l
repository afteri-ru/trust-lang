%%
[a-z]+      YY_TOKEN(NAME);
[0-9]+      YY_TOKEN(INT);
[ \t\n]+    ;
"+"         YY_TOKEN(PLUS);
%%